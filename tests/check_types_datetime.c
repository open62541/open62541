/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Representations of the DateTime in ISO 8601-1 and xs:dateTime. We accept all
 * variants with an unambiguous meaning in UA_DateTime_parse and in the XML and
 * JSON decoding. But we encode only the canonical representation. */

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/util.h>

#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *input;
    UA_Boolean valid;
    UA_Int16 year;
    UA_UInt16 month;
    UA_UInt16 day;
    UA_UInt16 hour;
    UA_UInt16 min;
    UA_UInt16 sec;
    UA_UInt32 fraction; /* in 100ns */
} DateTimeVariant;

#define VALID(INPUT, Y, MO, D, H, MI, S, F) {INPUT, true, Y, MO, D, H, MI, S, F}
#define INVALID(INPUT) {INPUT, false, 0, 0, 0, 0, 0, 0, 0}

static const DateTimeVariant variants[] = {
    /* Canonical format and separators */
    VALID("2025-03-04T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("20250304T123045Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T123045Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("20250304T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-0304T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:3045Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("20250304T123045+0100", 2025, 3, 4, 11, 30, 45, 0),
    VALID("2025-03-04t12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04t12:30:45z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:30:45z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04 12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    INVALID("2025-03-04_12:30:45Z"),
    INVALID("2025-01-01X00:00:00Z"),
    INVALID("2025-03-04T12-30-45Z"),
    INVALID("202503-04T12:30:45Z"), /* year 202503 or March 2025 */

    /* Surrounding whitespace */
    VALID(" 2025-03-04T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:30:45Z ", 2025, 3, 4, 12, 30, 45, 0),
    VALID("  2025-03-04  ", 2025, 3, 4, 0, 0, 0, 0),
    INVALID("2025-03-04T12:30:45 Z"),
    INVALID("2025-03-04  12:30:45Z"),

    /* Reduced precision of the time */
    VALID("2025-03-04T12:30Z", 2025, 3, 4, 12, 30, 0, 0),
    VALID("2025-03-04T12:30", 2025, 3, 4, 12, 30, 0, 0),
    VALID("2025-03-04T1230Z", 2025, 3, 4, 12, 30, 0, 0),
    VALID("20250304T1230Z", 2025, 3, 4, 12, 30, 0, 0),
    VALID("2025-03-04T12:30+01:00", 2025, 3, 4, 11, 30, 0, 0),
    VALID("2025-03-04T12Z", 2025, 3, 4, 12, 0, 0, 0),
    VALID("2025-03-04T12", 2025, 3, 4, 12, 0, 0, 0),
    VALID("20250304T12Z", 2025, 3, 4, 12, 0, 0, 0),
    VALID("2025-03-04T12+01:00", 2025, 3, 4, 11, 0, 0, 0),
    INVALID("2025-03-04T"),
    INVALID("2025-03-04T12:"),
    INVALID("2025-03-04T12:30:"),

    /* Fractions of hours and minutes are not supported */
    INVALID("2025-03-04T12.5Z"),
    INVALID("2025-03-04T12:30.5Z"),

    /* Date without the time */
    VALID("2025-03-04", 2025, 3, 4, 0, 0, 0, 0),
    VALID("20250304", 2025, 3, 4, 0, 0, 0, 0),
    VALID("2025-03-04Z", 2025, 3, 4, 0, 0, 0, 0),
    VALID("2025-03-04+01:00", 2025, 3, 3, 23, 0, 0, 0),
    VALID("2025-03-04-01:00", 2025, 3, 4, 1, 0, 0, 0),
    VALID("2025-03", 2025, 3, 1, 0, 0, 0, 0),
    VALID("2025", 2025, 1, 1, 0, 0, 0, 0),
    INVALID("2025-"),
    INVALID("2025-03-"),
    INVALID("202503"),    /* YYYYMM or YYMMDD */
    INVALID("202503-04"), /* year 202503 or March 2025 */
    INVALID("202"),
    INVALID("20"),
    INVALID(""),

    /* Week dates and ordinal dates are not supported */
    INVALID("2025-W10-2"),
    INVALID("2025-W10-2T12:30:45Z"),
    INVALID("2025-063"),
    INVALID("2025063"),
    INVALID("2025-063T12:30:45Z"),

    /* Components with missing digits */
    INVALID("2025-3-4T12:30:45Z"),
    INVALID("2025-03-04T1:02:03Z"),
    INVALID("2025-01-1-00:00:00Z"),
    INVALID("2025-01-:12:00:00Z"),
    INVALID("2025-03-04T-1:30:45Z"),

    /* Fraction of the second */
    VALID("2025-03-04T12:30:45.5Z", 2025, 3, 4, 12, 30, 45, 5000000),
    VALID("2025-03-04T12:30:45,5Z", 2025, 3, 4, 12, 30, 45, 5000000),
    VALID("2025-03-04T12:30:45.5", 2025, 3, 4, 12, 30, 45, 5000000),
    VALID("2025-03-04T12:30:45.500Z", 2025, 3, 4, 12, 30, 45, 5000000),
    VALID("2025-03-04T12:30:45.1234567Z", 2025, 3, 4, 12, 30, 45, 1234567),
    VALID("2025-03-04T12:30:45.123456789Z", 2025, 3, 4, 12, 30, 45, 1234567),
    VALID("2025-03-04T12:30:45.99999999Z", 2025, 3, 4, 12, 30, 45, 9999999),
    VALID("2025-03-04T12:30:45.Z", 2025, 3, 4, 12, 30, 45, 0),

    /* Time zone. A missing time zone is taken as UTC. */
    VALID("2025-03-04T12:30:45", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:30:45+01:00", 2025, 3, 4, 11, 30, 45, 0),
    VALID("2025-03-04T12:30:45+0100", 2025, 3, 4, 11, 30, 45, 0),
    VALID("2025-03-04T12:30:45+01", 2025, 3, 4, 11, 30, 45, 0),
    VALID("2025-03-04T12:30:45-01", 2025, 3, 4, 13, 30, 45, 0),
    VALID("2025-03-04T12:30:45+00:00", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:30:45-00:00", 2025, 3, 4, 12, 30, 45, 0),
    VALID("2025-03-04T12:30:45+14:00", 2025, 3, 3, 22, 30, 45, 0),
    VALID("2025-03-04T12:30:45+14:01", 2025, 3, 3, 22, 29, 45, 0),
    VALID("2025-03-04T12:30:45+23:59", 2025, 3, 3, 12, 31, 45, 0),
    VALID("2002-10-10T00:00:00+05:00", 2002, 10, 9, 19, 0, 0, 0), /* Part 6 */
    VALID("2002-10-09T19:00:00Z", 2002, 10, 9, 19, 0, 0, 0),
    VALID("2002-10-09T19:00:00", 2002, 10, 9, 19, 0, 0, 0),
    INVALID("2025-03-04T12:30:45+24:00"),
    INVALID("2025-03-04T12:30:45+00:60"),
    INVALID("2025-03-04T12:30:45+1"),
    INVALID("2025-03-04T12:30:45+01:"),
    INVALID("2025-03-04T12:30:45+"),
    INVALID("2025-03-04T12:30:45Z+01:00"),
    INVALID("2025-03-04T12:30:45UTC"),
    INVALID("2025-03-04T12:30:45X"),

    /* End of the day */
    VALID("2025-03-04T24:00:00Z", 2025, 3, 5, 0, 0, 0, 0),
    VALID("2025-12-31T24:00:00Z", 2026, 1, 1, 0, 0, 0, 0),
    VALID("2025-03-04T24:00:00.0Z", 2025, 3, 5, 0, 0, 0, 0),
    VALID("2025-03-04T24:00:00.000Z", 2025, 3, 5, 0, 0, 0, 0),
    VALID("2025-03-04T24:00Z", 2025, 3, 5, 0, 0, 0, 0),
    VALID("9999-12-31T24:00:00Z", 10000, 1, 1, 0, 0, 0, 0),
    INVALID("2025-03-04T24:00:00.1Z"),
    INVALID("2025-03-04T24:00:00.00000001Z"), /* below the DateTime resolution */
    INVALID("2025-03-04T24:00:01Z"),
    INVALID("2025-03-04T24:01:00Z"),

    /* Leap seconds are converted to the next instant */
    VALID("2016-12-31T23:59:60Z", 2017, 1, 1, 0, 0, 0, 0),
    VALID("2016-12-31T23:59:60.5Z", 2017, 1, 1, 0, 0, 0, 5000000),
    VALID("2017-01-01T05:29:60+05:30", 2017, 1, 1, 0, 0, 0, 0),
    VALID("2025-03-04T12:30:60Z", 2025, 3, 4, 12, 31, 0, 0),
    INVALID("2025-03-04T12:30:61Z"),

    /* Out-of-range time */
    INVALID("2025-03-04T25:00:00Z"),
    INVALID("2025-03-04T12:60:00Z"),
    INVALID("2025-01-01T25:61:61Z"),

    /* Calendar */
    VALID("2024-02-29T00:00:00Z", 2024, 2, 29, 0, 0, 0, 0),
    VALID("2000-02-29T00:00:00Z", 2000, 2, 29, 0, 0, 0, 0),
    INVALID("2025-02-29T00:00:00Z"),
    INVALID("1900-02-29T00:00:00Z"),
    INVALID("2025-02-31T00:00:00Z"),
    INVALID("2025-04-31T00:00:00Z"),
    INVALID("2025-00-01T00:00:00Z"),
    INVALID("2025-13-01T00:00:00Z"),
    INVALID("2025-01-00T00:00:00Z"),
    INVALID("99999-13-01T00:00:00Z"),

    /* Years */
    VALID("1500-01-01T00:00:00Z", 1500, 1, 1, 0, 0, 0, 0),
    VALID("1601-01-01T00:00:00Z", 1601, 1, 1, 0, 0, 0, 0),
    VALID("0000-01-01T00:00:00Z", 0, 1, 1, 0, 0, 0, 0),
    VALID("-0000-01-01T00:00:00Z", 0, 1, 1, 0, 0, 0, 0),
    VALID("-0001-01-01T00:00:00Z", -1, 1, 1, 0, 0, 0, 0),
    VALID("-0044-03-15T00:00:00Z", -44, 3, 15, 0, 0, 0, 0),
    VALID("999-01-01T00:00:00Z", 999, 1, 1, 0, 0, 0, 0),
    VALID("+2025-03-04T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("+12025-03-04T12:30:45Z", 12025, 3, 4, 12, 30, 45, 0),
    VALID("12025-03-04T12:30:45Z", 12025, 3, 4, 12, 30, 45, 0),
    VALID("12025-01-01T00:00:00Z", 12025, 1, 1, 0, 0, 0, 0),
    VALID("+002025-03-04T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    VALID("02025-03-04T12:30:45Z", 2025, 3, 4, 12, 30, 45, 0),
    INVALID("25-03-04T12:30:45Z"), /* 2025 or the year 25 */
    INVALID("--2025-03-04T12:30:45Z"),
    INVALID("0x123-01-01T00:00:00Z"),
    INVALID("0x12-01-02T01:02:03Z"),

    /* Not a DateTime */
    INVALID("2025-03-04T12:30:45Zjunk"),
    INVALID("2025/03/04T12:30:45Z"),
    INVALID("04.03.2025"),
    INVALID("1741091445"),
    INVALID("2025-03-04T12:30:45Z/2025-03-05T12:30:45Z"),
    INVALID("P1D"),
    INVALID("T12:30:45Z"),
    INVALID("not-a-date")
};

#define VARIANTS_SIZE (sizeof(variants) / sizeof(variants[0]))

/* Around the limits of the Int64. Values outside of the range are converted to
 * the earliest or latest DateTime. */
typedef struct {
    const char *input;
    UA_DateTime value;
} DateTimeLimit;

static const DateTimeLimit limits[] = {
    {"30828-09-14T02:48:05.4775806Z", UA_INT64_MAX - 1},
    {"30828-09-14T02:48:05.4775807Z", UA_INT64_MAX},
    {"30828-09-14T03:48:05.4775807+01:00", UA_INT64_MAX},
    {"30828-09-14T02:48:05.4775808Z", UA_INT64_MAX},
    {"30828-09-14T02:48:06Z", UA_INT64_MAX},
    {"67560-01-01T00:00:00Z", UA_INT64_MAX}, /* year 2024 if cast to 16 bit */
    {"99999-01-01T00:00:00Z", UA_INT64_MAX},
    {"99999999999999999999-01-01T00:00:00Z", UA_INT64_MAX},
    {"-27627-04-19T21:11:54.5224193Z", UA_INT64_MIN + 1},
    {"-27627-04-19T21:11:54.5224192Z", UA_INT64_MIN},
    {"-27627-04-19T20:11:54.5224192-01:00", UA_INT64_MIN},
    {"-27627-04-19T21:11:54.5224191Z", UA_INT64_MIN},
    {"-27627-04-19T21:11:54Z", UA_INT64_MIN},
    {"-40000-01-01T00:00:00Z", UA_INT64_MIN}, /* year 25536 if cast to 16 bit */
    {"-99999-01-01T00:00:00Z", UA_INT64_MIN},
    {"-99999999999999999999-01-01T00:00:00Z", UA_INT64_MIN}
};

#define LIMITS_SIZE (sizeof(limits) / sizeof(limits[0]))

/* Values with a special meaning in the JSON and XML encoding */
typedef struct {
    const char *input;
    UA_DateTime parsed;  /* UA_DateTime_parse */
    UA_DateTime decoded; /* JSON and XML */
} DateTimeSpecial;

#define YEAR_ONE (-50491123200LL * UA_DATETIME_SEC)
#define END_OF_9999 (265046774399LL * UA_DATETIME_SEC)

static const DateTimeSpecial specials[] = {
    {"0001-01-01T00:00:00Z", YEAR_ONE, 0},
    {"0001-01-01", YEAR_ONE, 0},
    {"0001-01-01T00:00:00.0000001Z", YEAR_ONE + 1, YEAR_ONE + 1},
    {"9999-12-31T23:59:58.9999999Z", END_OF_9999 - 1, END_OF_9999 - 1},
    {"9999-12-31T23:59:59Z", END_OF_9999, UA_INT64_MAX},
    {"9999-12-31T23:59:59.9999999Z", END_OF_9999 + 9999999, UA_INT64_MAX}
};

#define SPECIALS_SIZE (sizeof(specials) / sizeof(specials[0]))

/* The DateTime values and their expected encoding */
typedef struct {
    UA_DateTime value;
    const char *encoded;
    UA_Boolean exact; /* Decoding returns the original value */
} DateTimeEncoding;

static const DateTimeEncoding encodings[] = {
    {0, "0001-01-01T00:00:00Z", true},
    {1, "1601-01-01T00:00:00.0000001Z", true},
    {-1, "1600-12-31T23:59:59.9999999Z", true},
    {UA_DATETIME_UNIX_EPOCH, "1970-01-01T00:00:00Z", true},
    {UA_DATETIME_UNIX_EPOCH + 5000000, "1970-01-01T00:00:00.5Z", true},
    {UA_DATETIME_UNIX_EPOCH + 1234567, "1970-01-01T00:00:00.1234567Z", true},
    {UA_DATETIME_UNIX_EPOCH + 10 * UA_DATETIME_SEC, "1970-01-01T00:00:10Z", true},
    {YEAR_ONE, "0001-01-01T00:00:00Z", false},
    {YEAR_ONE - 1, "0001-01-01T00:00:00Z", false},
    {YEAR_ONE + 1, "0001-01-01T00:00:00.0000001Z", true},
    {UA_INT64_MIN, "0001-01-01T00:00:00Z", false},
    {END_OF_9999 - 1, "9999-12-31T23:59:58.9999999Z", true},
    {END_OF_9999, "9999-12-31T23:59:59Z", false},
    {END_OF_9999 + 1, "9999-12-31T23:59:59Z", false},
    {UA_INT64_MAX, "9999-12-31T23:59:59Z", true}
};

#define ENCODINGS_SIZE (sizeof(encodings) / sizeof(encodings[0]))

typedef UA_StatusCode (*DecodeFunc)(const char *input, UA_DateTime *out);
typedef void (*EncodeFunc)(UA_DateTime value, char *out, size_t outSize);

/* Use a buffer with the exact length. So that memory sanitizers detect when the
 * parsing continues beyond the end. */
static UA_ByteString
exactBuffer(const char *prefix, const char *input, const char *suffix) {
    size_t pre = strlen(prefix), in = strlen(input), suf = strlen(suffix);
    UA_ByteString buf;
    UA_StatusCode res = UA_ByteString_allocBuffer(&buf, pre + in + suf);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    if(buf.length == 0)
        return buf;
    memcpy(buf.data, prefix, pre);
    memcpy(buf.data + pre, input, in);
    memcpy(buf.data + pre + in, suffix, suf);
    return buf;
}

static UA_StatusCode
decodeParse(const char *input, UA_DateTime *out) {
    UA_ByteString buf = exactBuffer("", input, "");
    UA_StatusCode res = UA_DateTime_parse(out, buf);
    UA_ByteString_clear(&buf);
    return res;
}

#ifdef UA_ENABLE_XML_ENCODING
static UA_StatusCode
decodeXml(const char *input, UA_DateTime *out) {
    UA_ByteString buf = exactBuffer("<DateTime>", input, "</DateTime>");
    UA_StatusCode res = UA_decodeXml(&buf, out, &UA_TYPES[UA_TYPES_DATETIME], NULL);
    UA_ByteString_clear(&buf);
    return res;
}

static void
encodeXml(UA_DateTime value, char *out, size_t outSize) {
    UA_ByteString buf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeXml(&value, &UA_TYPES[UA_TYPES_DATETIME], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* Remove <DateTime> and </DateTime> */
    ck_assert_uint_gt(buf.length, 21);
    ck_assert_int_eq(memcmp(buf.data, "<DateTime>", 10), 0);
    ck_assert_int_eq(memcmp(buf.data + buf.length - 11, "</DateTime>", 11), 0);
    snprintf(out, outSize, "%.*s", (int)(buf.length - 21), (char*)buf.data + 10);
    UA_ByteString_clear(&buf);
}
#endif

#ifdef UA_ENABLE_JSON_ENCODING
static UA_StatusCode
decodeJson(const char *input, UA_DateTime *out) {
    UA_ByteString buf = exactBuffer("\"", input, "\"");
    UA_StatusCode res = UA_decodeJson(&buf, out, &UA_TYPES[UA_TYPES_DATETIME], NULL);
    UA_ByteString_clear(&buf);
    return res;
}

static void
encodeJson(UA_DateTime value, char *out, size_t outSize) {
    UA_ByteString buf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeJson(&value, &UA_TYPES[UA_TYPES_DATETIME], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* Remove the quotation marks */
    ck_assert_uint_gt(buf.length, 2);
    ck_assert(buf.data[0] == '"' && buf.data[buf.length-1] == '"');
    snprintf(out, outSize, "%.*s", (int)(buf.length - 2), (char*)buf.data + 1);
    UA_ByteString_clear(&buf);
}
#endif

static UA_DateTime
expectedDateTime(const DateTimeVariant *v) {
    UA_DateTimeStruct dts;
    memset(&dts, 0, sizeof(UA_DateTimeStruct));
    dts.year = v->year;
    dts.month = v->month;
    dts.day = v->day;
    dts.hour = v->hour;
    dts.min = v->min;
    dts.sec = v->sec;
    return UA_DateTime_fromStruct(dts) + (UA_DateTime)v->fraction;
}

static void
checkVariants(DecodeFunc decode) {
    for(size_t i = 0; i < VARIANTS_SIZE; i++) {
        const DateTimeVariant *v = &variants[i];
        UA_DateTime out = 0;
        UA_StatusCode res = decode(v->input, &out);
        if(!v->valid) {
            ck_assert_msg(res == UA_STATUSCODE_BADDECODINGERROR,
                          "'%s' was not rejected", v->input);
            continue;
        }
        ck_assert_msg(res == UA_STATUSCODE_GOOD, "'%s' was rejected", v->input);
        ck_assert_msg(out == expectedDateTime(v),
                      "'%s' was decoded as %lld instead of %lld", v->input,
                      (long long)out, (long long)expectedDateTime(v));
    }
}

/* Is this the xs:dateTime format with four digits for the year, UTC and no
 * trailing zeros in the fraction? */
static UA_Boolean
isCanonical(const char *str) {
    const char *format = "dddd-dd-ddTdd:dd:dd";
    size_t len = strlen(str), pos = 0;
    for(; format[pos] != 0; pos++) {
        if(pos >= len)
            return false;
        if(format[pos] == 'd' ? (str[pos] < '0' || str[pos] > '9')
                              : (str[pos] != format[pos]))
            return false;
    }
    if(strncmp(str, "0001", 4) < 0 || strncmp(&str[17], "59", 2) > 0)
        return false;
    if(str[pos] == '.') {
        size_t digits = strspn(&str[pos+1], "0123456789");
        if(digits < 1 || digits > 7 || str[pos+digits] == '0')
            return false;
        pos += digits + 1;
    }
    return strcmp(&str[pos], "Z") == 0;
}

/* Be lenient when decoding, but always encode the canonical format */
static void
checkReencode(DecodeFunc decode, EncodeFunc encode) {
    for(size_t i = 0; i < VARIANTS_SIZE; i++) {
        const DateTimeVariant *v = &variants[i];
        if(!v->valid)
            continue;
        UA_DateTime out = 0;
        ck_assert_uint_eq(decode(v->input, &out), UA_STATUSCODE_GOOD);

        char encoded[64];
        encode(out, encoded, sizeof(encoded));
        ck_assert_msg(isCanonical(encoded), "'%s' was encoded as '%s'",
                      v->input, encoded);

        /* Same value after the roundtrip? This excludes the null DateTime and
         * the years that cannot be encoded. */
        if(v->year < 1 || v->year > 9999)
            continue;
        UA_DateTime out2 = 1;
        ck_assert_uint_eq(decode(encoded, &out2), UA_STATUSCODE_GOOD);
        ck_assert_msg(out == out2, "'%s' has changed with the encoding '%s'",
                      v->input, encoded);
    }

    /* The leap second is encoded as the new year */
    UA_DateTime leap = 0;
    char encoded[64];
    ck_assert_uint_eq(decode("2016-12-31T23:59:60Z", &leap), UA_STATUSCODE_GOOD);
    encode(leap, encoded, sizeof(encoded));
    ck_assert_str_eq(encoded, "2017-01-01T00:00:00Z");
}

static void
checkLimits(DecodeFunc decode) {
    for(size_t i = 0; i < LIMITS_SIZE; i++) {
        UA_DateTime out = 1;
        UA_StatusCode res = decode(limits[i].input, &out);
        ck_assert_msg(res == UA_STATUSCODE_GOOD, "'%s' was rejected", limits[i].input);
        ck_assert_msg(out == limits[i].value, "'%s' was decoded as %lld instead of %lld",
                      limits[i].input, (long long)out, (long long)limits[i].value);
    }
}

static void
checkSpecials(DecodeFunc decode, UA_Boolean literal) {
    for(size_t i = 0; i < SPECIALS_SIZE; i++) {
        UA_DateTime out = 1;
        UA_DateTime expected = literal ? specials[i].parsed : specials[i].decoded;
        UA_StatusCode res = decode(specials[i].input, &out);
        ck_assert_msg(res == UA_STATUSCODE_GOOD, "'%s' was rejected", specials[i].input);
        ck_assert_msg(out == expected, "'%s' was decoded as %lld instead of %lld",
                      specials[i].input, (long long)out, (long long)expected);
    }
}

static void
checkEncode(DecodeFunc decode, EncodeFunc encode) {
    for(size_t i = 0; i < ENCODINGS_SIZE; i++) {
        char encoded[64];
        encode(encodings[i].value, encoded, sizeof(encoded));
        ck_assert_str_eq(encoded, encodings[i].encoded);
        ck_assert(isCanonical(encoded));

        UA_DateTime out = 1;
        ck_assert_uint_eq(decode(encoded, &out), UA_STATUSCODE_GOOD);
        if(encodings[i].exact)
            ck_assert_int_eq(out, encodings[i].value);

        /* The encoding is stable */
        char encoded2[64];
        encode(out, encoded2, sizeof(encoded2));
        ck_assert_str_eq(encoded, encoded2);
    }
}

START_TEST(parse_variants) {
    checkVariants(decodeParse);
} END_TEST

START_TEST(parse_limits) {
    checkLimits(decodeParse);
} END_TEST

START_TEST(parse_specials) {
    checkSpecials(decodeParse, true);
} END_TEST

#ifdef UA_ENABLE_XML_ENCODING
START_TEST(xml_variants) {
    checkVariants(decodeXml);
} END_TEST

START_TEST(xml_limits) {
    checkLimits(decodeXml);
} END_TEST

START_TEST(xml_specials) {
    checkSpecials(decodeXml, false);
} END_TEST

START_TEST(xml_reencode) {
    checkReencode(decodeXml, encodeXml);
} END_TEST

START_TEST(xml_encode) {
    checkEncode(decodeXml, encodeXml);
} END_TEST

/* xs:dateTime collapses whitespace including line breaks */
START_TEST(xml_whitespace) {
    UA_DateTime out = 0;
    ck_assert_uint_eq(decodeXml("\n\t 2025-03-04T12:30:45Z\r\n", &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(out, UA_DATETIME("2025-03-04T12:30:45Z"));
} END_TEST
#endif

#ifdef UA_ENABLE_JSON_ENCODING
START_TEST(json_variants) {
    checkVariants(decodeJson);
} END_TEST

START_TEST(json_limits) {
    checkLimits(decodeJson);
} END_TEST

START_TEST(json_specials) {
    checkSpecials(decodeJson, false);
} END_TEST

START_TEST(json_reencode) {
    checkReencode(decodeJson, encodeJson);
} END_TEST

START_TEST(json_encode) {
    checkEncode(decodeJson, encodeJson);
} END_TEST

/* The v1.05 JSON encoding writes null DateTimes as a JSON null */
START_TEST(json_decode_null) {
    UA_DateTime out = 1;
    UA_ByteString buf = UA_STRING("null");
    UA_StatusCode res = UA_decodeJson(&buf, &out, &UA_TYPES[UA_TYPES_DATETIME], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(out, 0);

    /* As a structure field */
    UA_ViewDescription vd;
    buf = UA_STRING("{\"Timestamp\":null,\"ViewVersion\":5}");
    res = UA_decodeJson(&buf, &vd, &UA_TYPES[UA_TYPES_VIEWDESCRIPTION], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(vd.timestamp, 0);
    ck_assert_uint_eq(vd.viewVersion, 5);
    UA_ViewDescription_clear(&vd);

    /* In a DataValue */
    UA_DataValue dv;
#ifdef UA_ENABLE_JSON_ENCODING_LEGACY
    buf = UA_STRING("{\"Value\":{\"Type\":1,\"Body\":true},\"SourceTimestamp\":null,"
                    "\"ServerTimestamp\":\"1970-01-01T00:00:00Z\"}");
#else
    buf = UA_STRING("{\"UaType\":1,\"Value\":true,\"SourceTimestamp\":null,"
                    "\"ServerTimestamp\":\"1970-01-01T00:00:00Z\"}");
#endif
    res = UA_decodeJson(&buf, &dv, &UA_TYPES[UA_TYPES_DATAVALUE], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dv.sourceTimestamp, 0);
    ck_assert_int_eq(dv.serverTimestamp, UA_DATETIME_UNIX_EPOCH);
    UA_DataValue_clear(&dv);

    /* As an array element */
    UA_Variant var;
#ifdef UA_ENABLE_JSON_ENCODING_LEGACY
    buf = UA_STRING("{\"Type\":13,\"Body\":[null,\"1970-01-01T00:00:00Z\",null]}");
#else
    buf = UA_STRING("{\"UaType\":13,\"Value\":[null,\"1970-01-01T00:00:00Z\",null]}");
#endif
    res = UA_decodeJson(&buf, &var, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&var, &UA_TYPES[UA_TYPES_DATETIME]));
    ck_assert_uint_eq(var.arrayLength, 3);
    ck_assert_int_eq(((UA_DateTime*)var.data)[0], 0);
    ck_assert_int_eq(((UA_DateTime*)var.data)[1], UA_DATETIME_UNIX_EPOCH);
    ck_assert_int_eq(((UA_DateTime*)var.data)[2], 0);
    UA_Variant_clear(&var);
} END_TEST

/* But we always write the full date. Other implementations might rely on it. */
START_TEST(json_encode_null) {
    UA_DateTime values[2] = {0, UA_DATETIME_UNIX_EPOCH};
    UA_Variant var;
    UA_Variant_init(&var);
    UA_Variant_setArray(&var, values, 2, &UA_TYPES[UA_TYPES_DATETIME]);
    UA_ByteString buf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeJson(&var, &UA_TYPES[UA_TYPES_VARIANT], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
#ifdef UA_ENABLE_JSON_ENCODING_LEGACY
    UA_String expected = UA_STRING("{\"Type\":13,\"Body\":[\"0001-01-01T00:00:00Z\","
                                   "\"1970-01-01T00:00:00Z\"]}");
#else
    UA_String expected = UA_STRING("{\"UaType\":13,\"Value\":[\"0001-01-01T00:00:00Z\","
                                   "\"1970-01-01T00:00:00Z\"]}");
#endif
    ck_assert(UA_String_equal(&buf, &expected));
    UA_ByteString_clear(&buf);

    UA_ViewDescription vd;
    UA_ViewDescription_init(&vd);
    res = UA_encodeJson(&vd, &UA_TYPES[UA_TYPES_VIEWDESCRIPTION], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    char encoded[256];
    snprintf(encoded, sizeof(encoded), "%.*s", (int)buf.length, (char*)buf.data);
    ck_assert_ptr_ne(strstr(encoded, "\"Timestamp\":\"0001-01-01T00:00:00Z\""), NULL);
    UA_ByteString_clear(&buf);
} END_TEST
#endif

static Suite *testSuite_datetime(void) {
    Suite *s = suite_create("DateTime Representations");

    TCase *tc_parse = tcase_create("Parse");
    tcase_add_test(tc_parse, parse_variants);
    tcase_add_test(tc_parse, parse_limits);
    tcase_add_test(tc_parse, parse_specials);
    suite_add_tcase(s, tc_parse);

#ifdef UA_ENABLE_XML_ENCODING
    TCase *tc_xml = tcase_create("XML");
    tcase_add_test(tc_xml, xml_variants);
    tcase_add_test(tc_xml, xml_limits);
    tcase_add_test(tc_xml, xml_specials);
    tcase_add_test(tc_xml, xml_reencode);
    tcase_add_test(tc_xml, xml_encode);
    tcase_add_test(tc_xml, xml_whitespace);
    suite_add_tcase(s, tc_xml);
#endif

#ifdef UA_ENABLE_JSON_ENCODING
    TCase *tc_json = tcase_create("JSON");
    tcase_add_test(tc_json, json_variants);
    tcase_add_test(tc_json, json_limits);
    tcase_add_test(tc_json, json_specials);
    tcase_add_test(tc_json, json_reencode);
    tcase_add_test(tc_json, json_encode);
    tcase_add_test(tc_json, json_decode_null);
    tcase_add_test(tc_json, json_encode_null);
    suite_add_tcase(s, tc_json);
#endif

    return s;
}

int main(void) {
    SRunner *sr = srunner_create(testSuite_datetime());
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
