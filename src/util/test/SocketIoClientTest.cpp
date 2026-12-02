// Regression tests for the engine.io / socket.io frame parsers
// (handleEngineIoMessage_ / handleSocketIoMessage_).
//
// Both handlers used to treat the frame as a NUL terminated C string: strlen()
// ran past the end of a buffer that is only `length` bytes long (ASan
// heap-buffer-overflow, found by fuzzing the websocket receive path with random
// bytes), and an empty or type-only frame was read at ptr[0] regardless. Every
// test here hands the handler a heap buffer sized exactly to the frame, so a
// read past the end is a sanitizer failure rather than a silent pass.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <mutex>
#include <vector>

#include "../SocketIoClient.h"
#include "TestSocketCompat.h"
#include "yyjson.h"

// SocketIoClient.h names SocketIoClientTest as a friend, so the class that
// reaches the private frame handlers has to be declared at global scope.
class SocketIoClientTest
{
public:
    static void feedEngine(SocketIoClient& client, const char* data, int length)
    {
        client.handleEngineIoMessage_(const_cast<char*>(data), length);
    }

    static void feedSocket(SocketIoClient& client, const char* data, int length)
    {
        client.handleSocketIoMessage_(const_cast<char*>(data), length);
    }

    static std::string connectErrorMessage(const std::string& payload)
    {
        return SocketIoClient::connectErrorMessage_(payload.data(), (int)payload.size());
    }

    static bool pingTimerRunning(SocketIoClient& client)
    {
        return client.pingTimer_.isRunning();
    }

    // authObj_ is only touched on the client's task thread, so the snapshot is
    // queued behind the publication it is checking; the test itself only ever
    // reads the mutex-protected copy.
    static void snapshotAuth(SocketIoClient& client, std::mutex& mx, std::string& slot)
    {
        client.enqueue_([&client, &mx, &slot]() {
            std::lock_guard<std::mutex> lk(mx);
            slot = client.authObj_;
        });
    }

    // Same for eventFnMap_: registered and looked up only on the task thread.
    static void snapshotEventCount(SocketIoClient& client, std::mutex& mx, int& slot)
    {
        client.enqueue_([&client, &mx, &slot]() {
            std::lock_guard<std::mutex> lk(mx);
            slot = (int) client.eventFnMap_.size();
        });
    }

    // Whether the websocketpp connection object has been created yet.
    static bool hasConnection(SocketIoClient& client)
    {
        return client.connection_ != nullptr;
    }
};

namespace
{
using Driver = SocketIoClientTest;


// A server that writes the instant it accepts. On a loopback connection its
// first bytes are in flight before the worker thread gets to the onConnect_()
// that connectImpl_() queues.
class EarlyWriteServer
{
public:
    explicit EarlyWriteServer(int connections)
        : fd_(testOpenSocket(AF_INET, SOCK_STREAM))
        , port_(0)
        , remaining_(connections)
    {
        int one = 1;
        testSetSockOpt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(fd_, (sockaddr*)&addr, sizeof(addr));
        socklen_t len = sizeof(addr);
        getsockname(fd_, (sockaddr*)&addr, &len);
        port_ = ntohs(addr.sin_port);
        listen(fd_, 8);

        thread_ = std::thread([this]() {
            while (remaining_-- > 0)
            {
                int client = testAccept(fd_);
                if (client < 0)
                {
                    return;
                }
                static const char OPEN[] = "0{\"pingInterval\":25000,\"pingTimeout\":20000}";
                send(client, OPEN, (int)(sizeof(OPEN) - 1), 0);

                // Close gracefully: FIN after the frame, then read what the
                // client sent (its HTTP upgrade request) until it closes too.
                // Closing with that request unread makes Windows send an RST
                // instead, which can discard the frame before the client has
                // read it (WSAECONNRESET, and no frame at all).
#if defined(_WIN32)
                shutdown(client, SD_SEND);
#else
                shutdown(client, SHUT_WR);
#endif // defined(_WIN32)
                testSetRecvTimeout(client, 2000);
                char discard[512];
                while (recv(client, discard, (int)sizeof(discard), 0) > 0)
                {
                }
                testCloseSocket(client);
            }
        });
    }

    ~EarlyWriteServer()
    {
#if defined(_WIN32)
        shutdown(fd_, SD_BOTH);
#else
        shutdown(fd_, SHUT_RDWR);
#endif // defined(_WIN32)
        testCloseSocket(fd_); // also wakes a pending accept()
        thread_.join();
    }

    int port() const { return port_; }

private:
    int fd_;
    int port_;
    int remaining_;
    std::thread thread_;
};

// Records whether the websocketpp connection object existed when the first
// frame reached onReceive_(). The receive thread only buffers what it reads and
// queues the dispatch on the worker thread, behind the onConnect_() that
// connectImpl_() queued before starting it, so the connection must already be
// there however early the far end writes.
class SocketIoOrderProbe : public SocketIoClient
{
public:
    std::atomic<bool> connectionAtFirstFrame{false};
    std::atomic<int> frames{0};

    // Shut down here, as ~SocketIoClient() does, but while this class's
    // onReceive_() override is still the one a queued dispatch would call:
    // left to the base destructor, the worker can make that virtual call
    // while this object's vptr is being reset (TSan: race on vptr).
    ~SocketIoOrderProbe() override
    {
        enableReconnect_.store(false, std::memory_order_relaxed);
        disconnect().wait();
        waitForAllTasksComplete_();
    }

protected:
    void onReceive_(char* buf, int length) override
    {
        if (frames.fetch_add(1, std::memory_order_relaxed) == 0)
        {
            connectionAtFirstFrame.store(SocketIoClientTest::hasConnection(*this),
                                         std::memory_order_release);
        }
        SocketIoClient::onReceive_(buf, length);
    }
};

// A heap buffer holding exactly `bytes`: reads past the end are out of bounds.
std::vector<char> frameOf(const std::string& bytes)
{
    return std::vector<char>(bytes.begin(), bytes.end());
}

bool test1OpenFrameSizedToThePayload()
{
    std::cout << "Test 1 (engine.io open, no NUL terminator): ";

    SocketIoClient client;
    auto frame = frameOf("0{\"pingInterval\":25000,\"pingTimeout\":20000}");

    Driver::feedEngine(client, frame.data(), (int)frame.size());

    // Parsed: the ping watchdog is armed. strlen() would have read past the
    // buffer here, and there is no NUL for it to stop at.
    bool result = Driver::pingTimerRunning(client);
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test2OpenFrameStopsAtTheLength()
{
    SocketIoClient client;
    // The frame is `payload` bytes long; the bytes after it are not part of it
    // and must never be read.
    const std::string payload = "0{\"pingInterval\":25000,\"pingTimeout\":20000}";
    std::string bytes = payload;
    bytes.push_back('\0');
    bytes += "not json";
    auto frame = frameOf(bytes);

    Driver::feedEngine(client, frame.data(), (int)payload.size());

    bool result = Driver::pingTimerRunning(client);
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test3EventFrameStopsAtTheLength()
{
    std::cout << "Test 3 (socket.io event parsed by length, not strlen): ";

    SocketIoClient client;
    std::string gotArg;
    // The callback runs on the client's task thread, so the counter and the
    // string it publishes need release/acquire ordering against this thread.
    std::atomic<int> events{0};
    client.on("onTest", [&](yyjson_val* params) {
        if (yyjson_is_arr(params) && yyjson_arr_size(params) == 1)
        {
            auto first = yyjson_arr_get(params, 0);
            if (first != nullptr && yyjson_is_str(first))
            {
                gotArg = yyjson_get_str(first);
            }
        }
        events.fetch_add(1, std::memory_order_release);
    });

    // '4' engine.io message wrapping a '2' socket.io event, followed by bytes
    // that must never be read: a strlen()-based parse would run past the end of
    // the buffer looking for the NUL.
    const std::string payload = "42[\"onTest\",[\"hello\"]]";
    std::string bytes = payload;
    bytes += "not json";
    auto frame = frameOf(bytes);
    Driver::feedEngine(client, frame.data(), (int)payload.size());

    // The handler queues the event on the connection's task queue: give it a
    // moment to run.
    for (int waited = 0; waited < 2000 && events.load(std::memory_order_acquire) == 0; waited += 50)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    bool result = (events.load(std::memory_order_acquire) == 1) && (gotArg == "hello");
    if (!result)
    {
        std::cout << "[" << events.load(std::memory_order_acquire) << " events, arg '" << gotArg << "']";
    }
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test4EmptyAndTypeOnlyFrames()
{
    std::cout << "Test 4 (empty, type-only and null frames): ";

    SocketIoClient client;

    // An empty frame must not read ptr[0]; a frame holding only the engine.io
    // type byte must not hand a zero-length payload to the socket.io parser.
    auto typeOnly = frameOf("4");
    Driver::feedEngine(client, typeOnly.data(), 1);

    Driver::feedEngine(client, nullptr, 0);
    Driver::feedSocket(client, nullptr, 0);

    std::cout << "PASS\n";
    return true;
}

bool test5TruncatedJsonIsIgnored()
{
    std::cout << "Test 5 (truncated JSON payload): ";

    SocketIoClient client;
    std::atomic<int> events{0}; // the callback runs on the client's task thread
    client.on("onTest", [&](yyjson_val*) { events++; });

    // Cut mid-value: nothing may be dispatched, and nothing may crash.
    auto frame = frameOf("42[\"onTest\",[\"hel");
    Driver::feedEngine(client, frame.data(), (int)frame.size());

    auto openBroken = frameOf("0{\"pingInterval\":");
    Driver::feedEngine(client, openBroken.data(), (int)openBroken.size());

    for (int waited = 0; waited < 500; waited += 50)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    bool result = (events.load(std::memory_order_acquire) == 0);
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test6RandomFrames()
{
    std::cout << "Test 6 (random frames of random length): ";

    // The fuzz sweep that found the strlen() overrun, with a fixed seed so a
    // regression still fails the suite deterministically.
    std::mt19937 rng(20261110);
    std::uniform_int_distribution<int> byteDist(0, 255);
    std::uniform_int_distribution<int> lenDist(0, 64);

    for (int i = 0; i < 500; i++)
    {
        SocketIoClient client;
        int len = lenDist(rng);
        std::vector<char> frame(len);
        for (int n = 0; n < len; n++)
        {
            frame[n] = (char)byteDist(rng);
        }
        Driver::feedEngine(client, frame.data(), len);
        Driver::feedSocket(client, frame.data(), len);
    }

    std::cout << "PASS\n";
    return true;
}
} // namespace

bool test7HugePingTimingsDontOverflow()
{
    std::cout << "Test 7 (huge ping timings from the server): ";

    // Each fits an int; their sum doesn't. Added as ints, that's a signed
    // overflow (UBSan); the timer must still be armed with a sane timeout.
    bool result = true;
    for (const char* json : {
             "0{\"pingInterval\":2000000000,\"pingTimeout\":2000000000}",
             "0{\"pingInterval\":9223372036854775807,\"pingTimeout\":1}",
             "0{\"pingInterval\":-2000000000,\"pingTimeout\":-2000000000}",
         })
    {
        SocketIoClient client;
        auto frame = frameOf(json);
        Driver::feedEngine(client, frame.data(), (int)frame.size());
        result &= Driver::pingTimerRunning(client);
    }
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test8AuthDictionaryPublication()
{
    std::cout << "Test 8 (auth dictionary: unusable doc, task-thread publication): ";

    // The snapshot storage is declared ahead of the clients so it is still
    // alive while their destructors drain the task queue.
    std::mutex mx;
    std::string seenRootless, seen;

    // A document with no root: yyjson_mut_write() returns NULL for it, and
    // assigning that straight to std::string threw std::logic_error out of the
    // library, which terminates the process.
    SocketIoClient rootless;
    rootless.setAuthDictionary(yyjson_mut_doc_new(nullptr));

    // The write itself is published through the client's task queue, because
    // the websocketpp open handler reads the member on that thread.
    SocketIoClient client;
    auto doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_str(doc, root, "callsign", "K6AQ");
    yyjson_mut_doc_set_root(doc, root);
    client.setAuthDictionary(doc); // takes ownership of doc

    Driver::snapshotAuth(rootless, mx, seenRootless);
    Driver::snapshotAuth(client, mx, seen);

    // The lock is not held across the sleep: doing that starves the task
    // thread that wants to take the snapshot.
    bool ready = false;
    for (int waited = 0; waited < 2000 && !ready; waited += 10)
    {
        {
            std::lock_guard<std::mutex> lk(mx);
            ready = !seenRootless.empty() && !seen.empty();
        }
        if (!ready)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    bool result;
    {
        std::lock_guard<std::mutex> lk(mx);
        result = (seenRootless == "{}") && (seen == "{\"callsign\":\"K6AQ\"}");
        if (!result)
        {
            std::cout << "[" << seenRootless << " / " << seen << "]";
        }
    }

    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test9UnknownEventNamesDoNotGrowTheMap()
{
    std::cout << "Test 9 (unknown event names don't register themselves): ";

    // Declared ahead of the client so the storage outlives the queue drain.
    std::mutex mx;
    int counted = -1;
    std::atomic<int> fired{0};

    SocketIoClient client;
    client.on("known", [&](yyjson_val*) { fired.fetch_add(1, std::memory_order_release); });

    // fireEvent() looked names up with operator[], which inserts a null entry
    // for each one that isn't registered: 200 frames naming fresh events grew
    // the map by 200, from data the far end chose.
    for (int i = 0; i < 200; i++)
    {
        auto frame = frameOf("42[\"unknown" + std::to_string(i) + "\",[]]");
        Driver::feedEngine(client, frame.data(), (int)frame.size());
    }

    // The registered handler still has to fire.
    auto known = frameOf("42[\"known\",[]]");
    Driver::feedEngine(client, known.data(), (int)known.size());

    // Queued behind every dispatch above, so the count is the final one.
    Driver::snapshotEventCount(client, mx, counted);

    bool ready = false;
    for (int waited = 0; waited < 2000 && !ready; waited += 10)
    {
        {
            std::lock_guard<std::mutex> lk(mx);
            ready = (counted >= 0);
        }
        if (!ready)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    bool result;
    {
        std::lock_guard<std::mutex> lk(mx);
        result = (counted == 1) && (fired.load(std::memory_order_acquire) == 1);
        if (!result)
        {
            std::cout << "[" << counted << " entries, " << fired.load(std::memory_order_acquire) << " fired]";
        }
    }

    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test10ConnectionExistsAtTheFirstFrame()
{
    std::cout << "Test 10 (websocketpp connection exists when the first frame arrives): ";

    // Several rounds: each server writes the instant it accepts, so its bytes
    // are in hand before the worker thread gets to onConnect_().
    bool result = true;
    for (int round = 0; round < 20 && result; round++)
    {
        EarlyWriteServer server(1);
        SocketIoOrderProbe probe;
        probe.connect("127.0.0.1", server.port(), false, false);

        // The websocketpp handshake then fails against this server, which is
        // fine: what matters is what onReceive_() found.
        for (int waited = 0; waited < 3000 && probe.frames.load(std::memory_order_acquire) == 0; waited += 10)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        result = (probe.frames.load(std::memory_order_acquire) > 0) &&
                 probe.connectionAtFirstFrame.load(std::memory_order_acquire);
        if (!result)
        {
            std::cout << "[round " << round << ": " << probe.frames.load(std::memory_order_acquire)
                      << " frames, connection=" << probe.connectionAtFirstFrame.load(std::memory_order_acquire) << "]";
        }
    }

    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

bool test11ConnectErrorReason()
{
    std::cout << "Test 11 (the reason in a CONNECT_ERROR packet): ";

    // The payload after "4": protocol 5 sends an object with "message"
    // (python-socketio adds "data" when it has any), protocol 4 a bare
    // string, either optionally after a namespace.
    const std::string reason = "callsign, version and grid_square are required";
    bool result = (Driver::connectErrorMessage("{\"message\":\"" + reason + "\"}") == reason);
    result &= (Driver::connectErrorMessage("{\"message\":\"" + reason + "\",\"data\":null}") == reason);
    result &= (Driver::connectErrorMessage("\"" + reason + "\"") == reason);
    result &= (Driver::connectErrorMessage("/admin,{\"message\":\"" + reason + "\"}") == reason);

    // An escaped NUL inside the reason is part of it, not the end of it.
    result &= (Driver::connectErrorMessage("{\"message\":\"a\\u0000b\"}") == std::string("a\0b", 3));

    // No reason, or none we can read.
    result &= (Driver::connectErrorMessage("").empty());
    result &= (Driver::connectErrorMessage("{}").empty());
    result &= (Driver::connectErrorMessage("{\"message\":42}").empty());
    result &= (Driver::connectErrorMessage("{\"message\":\"trunc").empty());
    result &= (Driver::connectErrorMessage("/admin").empty());
    std::cout << (result ? "PASS" : "FAIL") << "\n";
    return result;
}

int main()
{
    bool result = true;

    result &= test1OpenFrameSizedToThePayload();
    result &= test2OpenFrameStopsAtTheLength();
    result &= test3EventFrameStopsAtTheLength();
    result &= test4EmptyAndTypeOnlyFrames();
    result &= test5TruncatedJsonIsIgnored();
    result &= test6RandomFrames();
    result &= test7HugePingTimingsDontOverflow();
    result &= test8AuthDictionaryPublication();
    result &= test9UnknownEventNamesDoNotGrowTheMap();
    result &= test10ConnectionExistsAtTheFirstFrame();
    result &= test11ConnectErrorReason();

    return result ? 0 : -1;
}
