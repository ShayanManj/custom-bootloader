/* Minimal unit test runner. Each test file is its own executable:
 *
 *   TEST(name) { CHECK(...); CHECK_EQ(a, b); }
 *   TEST_MAIN()
 */
#ifndef TEST_H
#define TEST_H

#include <stdio.h>

#define TEST_MAX 128

static struct { const char *name; void (*fn)(void); } test_list_[TEST_MAX];
static int test_count_;
static int test_current_failed_;

#define TEST(id) \
    static void id(void); \
    __attribute__((constructor)) static void test_register_##id(void) \
    { \
        test_list_[test_count_].name = #id; \
        test_list_[test_count_++].fn = id; \
    } \
    static void id(void)

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("    %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            test_current_failed_ = 1; \
        } \
    } while (0)

#define CHECK_EQ(a, b) \
    do { \
        long long a_ = (long long)(a), b_ = (long long)(b); \
        if (a_ != b_) { \
            printf("    %s:%d: %s == %s failed: 0x%llx vs 0x%llx\n", \
                   __FILE__, __LINE__, #a, #b, a_, b_); \
            test_current_failed_ = 1; \
        } \
    } while (0)

#define TEST_MAIN() \
    int main(void) \
    { \
        int failed = 0; \
        for (int i = 0; i < test_count_; i++) { \
            test_current_failed_ = 0; \
            test_list_[i].fn(); \
            if (test_current_failed_) { \
                printf("  FAIL %s\n", test_list_[i].name); \
                failed++; \
            } \
        } \
        printf("%s: %d passed, %d failed\n", __FILE__, test_count_ - failed, failed); \
        return failed != 0; \
    }

#endif
