/* Host test for minijson.c: the read-only JSON lookup behind replies from
 * devices and web services (Homey, Home Assistant, Domoticz, Buienradar).
 * Synthetic input only.
 *   make test-minijson   (in src/) */
#include "../src/minijson.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* The string at path equals want (mj_str refuses objects and arrays). */
static int str_is(const char * json, const char * path, const char * want) {
    char buf[256];
    return mj_str(json, path, buf, sizeof buf) && !strcmp(buf, want);
}

/* The number at path equals want (a number held in a string counts too). */
static int num_is(const char * json, const char * path, double want) {
    double v = 0;
    return mj_num(json, path, &v) && fabs(v - want) < 1e-9;
}

int main(void) {
    char buf[64];
    double d = 0;

    /* Nested keys and array indices. */
    const char * j1 = "{\"a\":1,\"b\":{\"c\":[10,20,30]}}";
    CHECK(str_is(j1, "b.c[1]", "20"), "array index inside an object");
    CHECK(num_is(j1, "b.c[2]", 30), "last array element");
    CHECK(num_is(j1, "a", 1), "top-level number");
    CHECK(str_is(j1, "b.c[0]", "10"), "first array element");

    /* Missing keys, bad indices and wrong types are not found. */
    CHECK(mj_find(j1, "zz", NULL) == NULL, "missing key");
    CHECK(mj_find(j1, "b.c[3]", NULL) == NULL, "index past the end");
    CHECK(mj_find(j1, "b.c[-1]", NULL) == NULL, "negative index");
    CHECK(mj_find(j1, "b.c[x]", NULL) == NULL, "index that is not a number");
    CHECK(mj_find(j1, "a.b", NULL) == NULL, "key into a number");
    CHECK(mj_find(j1, "b[0]", NULL) == NULL, "index into an object");
    CHECK(mj_str(j1, "zz", buf, sizeof buf) == 0, "mj_str: missing key");
    CHECK(mj_num(j1, "zz", &d) == 0, "mj_num: missing key");
    CHECK(mj_bool(j1, "zz") == 0, "mj_bool: missing key");
    CHECK(mj_str(j1, "b", buf, sizeof buf) == 0, "mj_str: object is not a string");
    CHECK(mj_str(j1, "b.c", buf, sizeof buf) == 0, "mj_str: array is not a string");

    /* Whitespace of every kind between tokens. */
    CHECK(str_is("{ \n\t\"x\" \r\n : \t \"v\" \n }", "x", "v"), "whitespace around tokens");

    /* Escapes inside strings; braces and colons inside strings do not count. */
    const char * j3 = "{\"s\":\"a\\\"b\\\\c\\/d\\n\\t\\r\\b\\f\",\"t\":{\"u\":\"x:{y}[z]\"},\"n\":7}";
    CHECK(str_is(j3, "s", "a\"b\\c/d\n\t\r\b\f"), "escapes in a string");
    CHECK(str_is(j3, "t.u", "x:{y}[z]"), "braces and brackets inside a string");
    CHECK(num_is(j3, "n", 7), "value after an escaped string");

    /* \u escapes become UTF-8: A, e with acute, euro sign. */
    const char * j4 = "{\"s\":\"\\u0041\\u00e9\\u20ac\"}";
    CHECK(str_is(j4, "s", "A\xc3\xa9\xe2\x82\xac"), "\\u escapes to UTF-8");

    /* Output buffers are never overrun and always end in NUL. */
    char small[4];
    CHECK(mj_str("{\"s\":\"abcdefgh\"}", "s", small, sizeof small) == 1 && !strcmp(small, "abc"),
          "value cut to n-1 characters");
    char tiny[2];
    const char * j5 = "{\"s\":\"\\u20ac\"}";
    CHECK(mj_str(j5, "s", tiny, sizeof tiny) == 1 && tiny[0] == 0,
          "euro sign does not fit: nothing written");
    CHECK(mj_str(j5, "s", tiny, 0) == 0, "zero-size buffer");

    /* Numbers: exponent, number held in a string, and text that is not a number. */
    const char * j6 = "{\"n\":-12.5e1,\"q\":\"12.5\",\"bad\":\"abc\",\"t\":true}";
    CHECK(num_is(j6, "n", -125), "exponent number");
    CHECK(str_is(j6, "n", "-12.5e1"), "number copied as written");
    CHECK(num_is(j6, "q", 12.5), "number held in a string");
    CHECK(mj_num(j6, "bad", &d) == 0, "text is not a number");
    CHECK(mj_num(j6, "t", &d) == 0, "true is not a number");

    /* Booleans. */
    const char * j7 = "{\"a\":true,\"b\":false,\"c\":1,\"d\":0,\"e\":\"true\","
                      "\"f\":\"1\",\"g\":null,\"h\":\"yes\"}";
    CHECK(mj_bool(j7, "a") == 1, "true");
    CHECK(mj_bool(j7, "b") == 0, "false");
    CHECK(mj_bool(j7, "c") == 1, "1");
    CHECK(mj_bool(j7, "d") == 0, "0");
    CHECK(mj_bool(j7, "e") == 1, "\"true\" as a string");
    CHECK(mj_bool(j7, "f") == 1, "\"1\" as a string");
    CHECK(mj_bool(j7, "g") == 0, "null");
    CHECK(mj_bool(j7, "h") == 0, "\"yes\" is not true");

    /* Arrays of objects: index, walk, and mj_find() result used as a new root. */
    const char * j8 = "[{\"n\":\"x\"},{\"n\":\"y\"},{\"n\":\"z\"}]";
    CHECK(str_is(j8, "[2].n", "z"), "index into an array of objects");
    int count = 0;
    for (;; count++) {
        char path[16], name[8];
        snprintf(path, sizeof path, "[%d].n", count);
        if (!mj_str(j8, path, name, sizeof name)) break;
    }
    CHECK(count == 3, "walked %d elements, expected 3", count);
    const char * items = mj_find("{\"items\":[{\"n\":\"p\"},{\"n\":\"q\"}]}", "items", NULL);
    CHECK(items && items[0] == '[', "mj_find returns the array start");
    CHECK(items && str_is(items, "[1].n", "q"), "array start used as the next root");
    int len = 0;
    CHECK(mj_find("{\"a\":\"xyz\"}", "a", &len) != NULL && len == 5,
          "len includes the quotes: %d", len);

    /* Malformed JSON: nothing found, no crash. */
    CHECK(mj_find("", "a", NULL) == NULL, "empty input");
    CHECK(mj_find(NULL, "a", NULL) == NULL, "NULL input");
    CHECK(mj_find("{\"a\" 1}", "a", NULL) == NULL, "missing colon");
    CHECK(mj_find("{\"a\":}", "a", NULL) == NULL, "empty value");
    CHECK(mj_find("{\"a\":1,}", "b", NULL) == NULL, "trailing comma");
    CHECK(mj_find("{\"a\":\"unterminated", "a", NULL) == NULL, "unterminated string");
    CHECK(mj_find("{\"a\":\"x\\", "a", NULL) == NULL, "backslash at the end");
    CHECK(mj_find("[1,2", "[5]", NULL) == NULL, "array cut short");

    /* Hostile nesting: the depth limit stops the recursion. */
    static char deep[100001];
    memset(deep, '[', 100000);
    deep[100000] = 0;
    CHECK(mj_find(deep, "[1]", NULL) == NULL, "100000 nested arrays");
    char nest[256];
    size_t k = 0;
    nest[k++] = '[';
    for (int i = 0; i < 40; i++) nest[k++] = '[';
    for (int i = 0; i < 40; i++) nest[k++] = ']';
    memcpy(nest + k, ",2]", 4);     /* copies the NUL too */
    CHECK(mj_find(nest, "[1]", NULL) == NULL, "sibling after 40 levels of nesting");
    CHECK(str_is("[[[[1]]]]", "[0][0][0][0]", "1"), "4 levels of nesting work");

    /* Duplicate keys: the first one wins. */
    CHECK(num_is("{\"a\":1,\"a\":2}", "a", 1), "first of two equal keys");

    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
