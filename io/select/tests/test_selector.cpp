// ────────────────────────────────────────────────────────────────────
// Smoke tests for select_lab::Selector
//
// These tests are written BEFORE the implementation. They will fail
// until you fill in the TODO stubs in src/selector.cpp.
// ────────────────────────────────────────────────────────────────────

#include "select/selector.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <vector>

#ifdef PLATFORM_WINDOWS
    #error "Tests are POSIX-only for now. Add WSAStartup / closesocket for Windows."
#else
    #include <unistd.h>
    #include <sys/socket.h>
    #include <fcntl.h>
#endif

using namespace select_lab;

// ── helpers ─────────────────────────────────────────────────────────
static int test_count   = 0;
static int pass_count   = 0;
static int fail_count   = 0;

#define TEST(name)                                                     \
    do {                                                               \
        test_count++;                                                  \
        std::cout << "  [" << test_count << "] " << name << " ... ";   \
    } while(0)

#define PASS()                                                         \
    do {                                                               \
        pass_count++;                                                  \
        std::cout << "PASS\n";                                         \
    } while(0)

#define FAIL(msg)                                                      \
    do {                                                               \
        fail_count++;                                                  \
        std::cout << "FAIL — " << msg << "\n";                        \
    } while(0)

#define CHECK(cond, msg)                                               \
    do {                                                               \
        if (!(cond)) { FAIL(msg); return; }                            \
    } while(0)

// ── tests ───────────────────────────────────────────────────────────

static void test_add_and_contains() {
    TEST("add + contains");
    Selector sel;
    CHECK(sel.count() == 0, "count should be 0 initially");

    // Use a real fd: pipe
    int fds[2];
    CHECK(::pipe(fds) == 0, "pipe failed");
    int read_end  = fds[0];
    int write_end = fds[1];

    CHECK(sel.add(read_end,  static_cast<int>(Selector::Event::READ)),  "add read_end failed");
    CHECK(sel.add(write_end, static_cast<int>(Selector::Event::WRITE)), "add write_end failed");
    CHECK(sel.count() == 2,          "count should be 2");
    CHECK(sel.contains(read_end),    "should contain read_end");
    CHECK(sel.contains(write_end),   "should contain write_end");
    CHECK(!sel.contains(99999),      "should NOT contain random fd");

    ::close(read_end);
    ::close(write_end);
    PASS();
}

static void test_add_duplicate() {
    TEST("add duplicate fd should fail");
    Selector sel;
    int fds[2];
    ::pipe(fds);

    CHECK(sel.add(fds[0], static_cast<int>(Selector::Event::READ)), "first add should succeed");
    CHECK(!sel.add(fds[0], static_cast<int>(Selector::Event::WRITE)), "duplicate add should fail");
    CHECK(sel.count() == 1, "count should still be 1");

    ::close(fds[0]);
    ::close(fds[1]);
    PASS();
}

static void test_remove() {
    TEST("remove");
    Selector sel;
    int fds[2];
    ::pipe(fds);

    sel.add(fds[0], static_cast<int>(Selector::Event::READ));
    CHECK(sel.count() == 1, "count should be 1 after add");

    CHECK(sel.remove(fds[0]),        "remove should succeed");
    CHECK(sel.count() == 0,          "count should be 0 after remove");
    CHECK(!sel.contains(fds[0]),     "should no longer contain removed fd");
    CHECK(!sel.remove(fds[0]),       "second remove should fail (already removed)");

    ::close(fds[0]);
    ::close(fds[1]);
    PASS();
}

static void test_modify() {
    TEST("modify event mask");
    Selector sel;
    int fds[2];
    ::pipe(fds);

    sel.add(fds[0], static_cast<int>(Selector::Event::READ));
    // modify to WRITE only
    CHECK(sel.modify(fds[0], static_cast<int>(Selector::Event::WRITE)), "modify should succeed");
    CHECK(!sel.modify(99999, 0), "modify non-existent fd should fail");

    ::close(fds[0]);
    ::close(fds[1]);
    PASS();
}

static void test_clear() {
    TEST("clear all fds");
    Selector sel;
    int fds[2];
    ::pipe(fds);

    sel.add(fds[0], static_cast<int>(Selector::Event::READ));
    sel.add(fds[1], static_cast<int>(Selector::Event::WRITE));
    CHECK(sel.count() == 2, "count should be 2");

    sel.clear();
    CHECK(sel.count() == 0,          "count should be 0 after clear");
    CHECK(!sel.contains(fds[0]),     "should not contain old fd");
    CHECK(!sel.contains(fds[1]),     "should not contain old fd");

    ::close(fds[0]);
    ::close(fds[1]);
    PASS();
}

static void test_wait_readable() {
    TEST("wait — detects readable fd");
    Selector sel;
    int fds[2];
    ::pipe(fds);
    int read_end  = fds[0];
    int write_end = fds[1];

    // Write something so the read end is immediately readable
    const char* msg = "hello";
    ::write(write_end, msg, strlen(msg));

    sel.add(read_end, static_cast<int>(Selector::Event::READ));

    std::vector<Selector::ActiveEvent> events;
    int n = sel.wait(events, 100);  // 100 ms timeout
    CHECK(n > 0, "should detect readable fd within 100 ms");
    CHECK(events.size() >= 1, "should have at least 1 active event");

    bool found = false;
    for (auto& ev : events) {
        if (ev.fd == read_end && (ev.events & static_cast<int>(Selector::Event::READ))) {
            found = true;
            break;
        }
    }
    CHECK(found, "read_end should be in active events with READ flag");

    ::close(read_end);
    ::close(write_end);
    PASS();
}

static void test_wait_timeout() {
    TEST("wait — timeout returns 0");
    Selector sel;
    int fds[2];
    ::pipe(fds);
    int read_end = fds[0];
    ::close(fds[1]);  // close write end, nothing to read

    sel.add(read_end, static_cast<int>(Selector::Event::READ));

    std::vector<Selector::ActiveEvent> events;
    int n = sel.wait(events, 50);  // 50 ms timeout, no data
    CHECK(n == 0, "should return 0 on timeout (no data written)");

    ::close(read_end);
    PASS();
}

static void test_wait_writable() {
    TEST("wait — detects writable fd");
    Selector sel;
    int fds[2];
    ::pipe(fds);
    int write_end = fds[1];

    sel.add(write_end, static_cast<int>(Selector::Event::WRITE));

    std::vector<Selector::ActiveEvent> events;
    int n = sel.wait(events, 100);
    CHECK(n > 0, "pipe write end should be immediately writable");

    ::close(fds[0]);
    ::close(write_end);
    PASS();
}

// ── main ────────────────────────────────────────────────────────────
int main() {
    std::cout << "=== Selector Tests ===\n\n";

    test_add_and_contains();
    test_add_duplicate();
    test_remove();
    test_modify();
    test_clear();
    test_wait_readable();
    test_wait_timeout();
    test_wait_writable();

    std::cout << "\n=== Results ===\n";
    std::cout << "  Total:  " << test_count << "\n";
    std::cout << "  Passed: " << pass_count << "\n";
    std::cout << "  Failed: " << fail_count << "\n";

    return fail_count > 0 ? 1 : 0;
}
