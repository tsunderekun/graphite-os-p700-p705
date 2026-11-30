// Host unit test for the pure password logic. chpasswd is never executed:
// validation, the stdin line, the marker and the wipe are checked directly.
#include "password.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                     \
    } while (0)

using R = password::Result;

static bool same(const std::string &a, const char *b) { return a == b; }
static bool same(const std::string &a, const std::string &b) { return a == b; }

static void test_validation() {
    // Empty and the default password.
    CHECK(password::validate("", "") == R::Empty);
    CHECK(password::validate("", "repeat66") == R::Empty);
    CHECK(password::validate("147147", "147147") == R::IsDefault);
    // A 6-character default must be reported as such, not as "too short".
    CHECK(password::validate("147147", "") == R::IsDefault);

    // Length: 8..63 characters.
    CHECK(password::validate("1234567", "1234567") == R::TooShort);
    CHECK(password::validate("12345678", "12345678") == R::Ok);
    CHECK(password::validate(std::string(63, 'a'), std::string(63, 'a')) ==
          R::Ok);
    CHECK(password::validate(std::string(64, 'a'), std::string(64, 'a')) ==
          R::TooLong);

    // Matching.
    CHECK(password::validate("password1", "password2") == R::Mismatch);
    CHECK(password::validate("password1", "") == R::Mismatch);

    // Spaces are ordinary characters and are not trimmed.
    CHECK(password::validate("pass word 1", "pass word 1") == R::Ok);
    CHECK(password::validate(" pass 12 ", " pass 12 ") == R::Ok);
    CHECK(password::validate(" pass 12 ", "pass 12") == R::Mismatch);

    // Unicode: length is counted in characters, not bytes. "пароль" is six
    // characters (twelve bytes) and must fail; eight characters pass.
    const std::string cyr6 =
        "\xD0\xBF\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C";
    const std::string cyr8 = cyr6 + "!!";
    CHECK(cyr6.size() == 12);
    CHECK(password::char_count(cyr6) == 6);
    CHECK(password::char_count(cyr8) == 8);
    CHECK(password::validate(cyr6, cyr6) == R::TooShort);
    CHECK(password::validate(cyr8, cyr8) == R::Ok);
    CHECK(password::validate(cyr8, cyr8 + "!") == R::Mismatch);

    // 4-byte UTF-8 (emoji) counts as one character each.
    const std::string emoji8 =
        "\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80"
        "\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80\xF0\x9F\x98\x80";
    CHECK(emoji8.size() == 32);
    CHECK(password::char_count(emoji8) == 8);
    CHECK(password::validate(emoji8, emoji8) == R::Ok);

    // Control characters would break chpasswd's one-line format.
    CHECK(password::validate("pass\nword", "pass\nword") == R::BadChar);
    CHECK(password::validate("pass\rword", "pass\rword") == R::BadChar);
    CHECK(password::validate("pass\tword", "pass\tword") == R::BadChar);
    CHECK(password::validate(std::string("pass\0word", 9),
                             std::string("pass\0word", 9)) == R::BadChar);
    CHECK(password::validate("password1", "pass\nword") == R::BadChar);

    // Every failure has a message; Ok has none.
    CHECK(std::string(password::error_text(R::Ok)).empty());
    CHECK(!std::string(password::error_text(R::Empty)).empty());
    CHECK(!std::string(password::error_text(R::TooShort)).empty());
    CHECK(!std::string(password::error_text(R::TooLong)).empty());
    CHECK(!std::string(password::error_text(R::Mismatch)).empty());
    CHECK(!std::string(password::error_text(R::IsDefault)).empty());
    CHECK(!std::string(password::error_text(R::BadChar)).empty());
}

static void test_line() {
    CHECK(same(password::chpasswd_line("user", "secret12"), "user:secret12\n"));
    // The password is the rest of the line; a colon in it is legal for
    // chpasswd, which splits on the first one only.
    CHECK(same(password::chpasswd_line("user", "a:b c"), "user:a:b c\n"));
    // Spaces and UTF-8 are passed byte for byte.
    const std::string cyr = "\xD0\xBF\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C!";
    CHECK(same(password::chpasswd_line("user", cyr), "user:" + cyr + "\n"));
    CHECK(same(password::chpasswd_line("user", " pass 12 "), "user: pass 12 \n"));
    // 63 characters, the longest accepted password.
    std::string max(63, 'z');
    CHECK(password::chpasswd_line("user", max) == "user:" + max + "\n");
    // Unrepresentable pairs return an empty line, never a broken one.
    CHECK(password::chpasswd_line("", "secret12").empty());
    CHECK(password::chpasswd_line("user", "").empty());
    CHECK(password::chpasswd_line("us:er", "secret12").empty());
    CHECK(password::chpasswd_line("us\ner", "secret12").empty());
    CHECK(password::chpasswd_line("user", "sec\nret12").empty());
    CHECK(password::chpasswd_line("user", "sec\rret12").empty());
    CHECK(password::chpasswd_line("user", std::string("sec\0ret", 7)).empty());
    // Only one trailing newline, no extra tokens.
    std::string one = password::chpasswd_line("user", "secret12");
    CHECK(one.size() == std::strlen("user:secret12\n"));
    CHECK(one.find('\n') == one.size() - 1);
}

static void test_wipe() {
    std::string s = "secret-password";
    size_t cap = s.capacity();
    password::wipe(s);
    CHECK(s.empty());
    CHECK(s.capacity() == cap);           // buffer kept, bytes were zeroed
    password::wipe(s);                    // idempotent
    CHECK(s.empty());

    std::string long_s(4096, 'x');
    password::wipe(long_s);
    CHECK(long_s.empty());
    CHECK(long_s.capacity() >= 4096);

    // A wiped string is still a normal string.
    s = "again";
    CHECK(s == "again");
}

static void test_marker() {
    char dir[] = "/tmp/graphite-password-test-XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    std::string marker = std::string(dir) + "/graphite-default-password";
    CHECK(setenv("GRAPHITE_DEFAULT_PASSWORD_MARKER", marker.c_str(), 1) == 0);
    CHECK(same(password::marker_path(), marker));
    CHECK(!password::default_active());
    CHECK(password::clear_marker());       // absent marker counts as gone

    FILE *f = std::fopen(marker.c_str(), "w");
    CHECK(f != nullptr);
    if (f) {
        std::fputs("default password in use\n", f);
        std::fclose(f);
    }
    CHECK(password::default_active());
    CHECK(password::clear_marker());
    CHECK(!password::default_active());
    CHECK(password::clear_marker());       // idempotent
    CHECK(unlink(marker.c_str()) != 0);    // already removed

    // Default path is used when the env var is empty.
    CHECK(setenv("GRAPHITE_DEFAULT_PASSWORD_MARKER", "", 1) == 0);
    CHECK(same(password::marker_path(), "/etc/graphite-default-password"));
    unsetenv("GRAPHITE_DEFAULT_PASSWORD_MARKER");
    rmdir(dir);
}

int main() {
    test_validation();
    test_line();
    test_wipe();
    test_marker();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
