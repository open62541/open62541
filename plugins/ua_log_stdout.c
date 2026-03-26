/* This work is licensed under a Creative Commons CCZero 1.0 Universal License.
 * See http://creativecommons.org/publicdomain/zero/1.0/ for more information.
 *
 *    Copyright 2016-2018 (c) Fraunhofer IOSB (Author: Julius Pfrommer)
 *    Copyright 2017 (c) Thomas Stalder, Blue Time Concept SA
 */

#include <open62541/plugin/log_stdout.h>
#include <open62541/types.h>

#include <stdio.h>

#ifdef _WIN32
# include <VersionHelpers.h>
#endif

#include "mp_printf.h"

/* ANSI escape sequences for color output taken from here:
 * https://stackoverflow.com/questions/3219393/stdlib-and-colored-output-in-c*/

#ifdef UA_ARCHITECTURE_POSIX
# define ANSI_COLOR_RED     "\x1b[31m"
# define ANSI_COLOR_GREEN   "\x1b[32m"
# define ANSI_COLOR_YELLOW  "\x1b[33m"
# define ANSI_COLOR_MAGENTA "\x1b[35m"
# define ANSI_COLOR_RESET   "\x1b[0m"
#elif defined(_WIN32)
static const char *ANSI_COLOR_RED     = "";
static const char *ANSI_COLOR_GREEN   = "";
static const char *ANSI_COLOR_YELLOW  = "";
static const char *ANSI_COLOR_MAGENTA = "";
static const char *ANSI_COLOR_RESET   = "";

static void
initAnsiColors(void) {
    if (IsWindows10OrGreater()) {
        ANSI_COLOR_RED     = "\x1b[31m";
        ANSI_COLOR_GREEN   = "\x1b[32m";
        ANSI_COLOR_YELLOW  = "\x1b[33m";
        ANSI_COLOR_MAGENTA = "\x1b[35m";
        ANSI_COLOR_RESET   = "\x1b[0m";
    }
}
#else
# define ANSI_COLOR_RED     ""
# define ANSI_COLOR_GREEN   ""
# define ANSI_COLOR_YELLOW  ""
# define ANSI_COLOR_MAGENTA ""
# define ANSI_COLOR_RESET   ""
#endif

static const char *
getLogLevelColor(int slot) {
    switch(slot) {
    case 2: return ANSI_COLOR_GREEN;
    case 3: return ANSI_COLOR_YELLOW;
    case 4: return ANSI_COLOR_RED;
    default: return ANSI_COLOR_MAGENTA;
    }
}

static const char *
getLogLevelName(int slot) {
    switch(slot) {
    case 0: return "trace";
    case 1: return "debug";
    case 2: return "info";
    case 3: return "warn";
    case 4: return "error";
    default: return "fatal";
    }
}

static const char *
logCategoryNames[UA_LOGCATEGORIES] =
    {"network", "channel", "session", "server", "client",
     "application", "security", "eventloop", "pubsub", "discovery"};

static const char *
logCategoryName(UA_LogCategory category) {
    if((UA_UInt32)category >= UA_LOGCATEGORIES)
        return "unknown";
    return logCategoryNames[category];
}

#ifdef __clang__
__attribute__((__format__(__printf__, 4 , 0)))
#endif
static void
UA_Log_Stdout_log(void *context, UA_LogLevel level, UA_LogCategory category,
                  const char *msg, va_list args) {
    /* MinLevel encoded in the context pointer */
    UA_LogLevel minLevel = (UA_LogLevel)(uintptr_t)context;
    if(minLevel > level)
        return;

    UA_Int64 tOffset = UA_DateTime_localTimeUtcOffset();
    UA_DateTimeStruct dts = UA_DateTime_toStruct(UA_DateTime_now() + tOffset);

    int logLevelSlot = ((int)level / 100) - 1;
    if(logLevelSlot < 0 || logLevelSlot > 5)
        logLevelSlot = 5; /* Set to fatal if the level is outside the range */

#define STDOUT_LOGBUFSIZE 512
    char logbuf[STDOUT_LOGBUFSIZE];
    mp_vsnprintf(logbuf, STDOUT_LOGBUFSIZE, msg, args);

    /* A single stdio call keeps the prefix and message together. */
    printf("[%04u-%02u-%02u %02u:%02u:%02u.%03u (UTC%+05d)] %s%s/%s%s\t%s\n",
           dts.year, dts.month, dts.day, dts.hour, dts.min, dts.sec, dts.milliSec,
           (int)(tOffset / UA_DATETIME_SEC / 36), getLogLevelColor(logLevelSlot),
           getLogLevelName(logLevelSlot),
           logCategoryName(category), ANSI_COLOR_RESET, logbuf);
    (void)fflush(stdout); /* Logging is best-effort and cannot report failure. */
}

static void
UA_Log_Stdout_clear(UA_Logger *logger) {
    UA_free(logger);
}

const UA_Logger UA_Log_Stdout_ = {UA_Log_Stdout_log, NULL, NULL};
const UA_Logger *UA_Log_Stdout = &UA_Log_Stdout_;

UA_Logger
UA_Log_Stdout_withLevel(UA_LogLevel minlevel) {
    UA_Logger logger =
        {UA_Log_Stdout_log, (void*)(uintptr_t)minlevel, NULL};
    return logger;
}

UA_Logger *
UA_Log_Stdout_new(UA_LogLevel minlevel) {
#ifdef _WIN32
    initAnsiColors();
#endif
    UA_Logger *logger = (UA_Logger*)UA_malloc(sizeof(UA_Logger));
    if(!logger)
        return NULL;
    *logger = UA_Log_Stdout_withLevel(minlevel);
    logger->clear = UA_Log_Stdout_clear;
    return logger;
}
