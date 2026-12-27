// SPDX-License-Identifier: GPL-3.0-or-later
//
// Documents with anything in them: spoil() puts odd values into one, or takes
// some out. srand() says which.

#pragma once

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

static cJSON *odd(void)
{
    static const double N[] = {0, 1, -1, 2, 3, 100, 255, 65535, 65536, 4294967296.0, -2147483649.0, 1e30, -1e308, 0.5, 21.7};
    static const char *T[] = {"", "$", "alt", "on", "toggle", "single", "7:00", "07:00", "24:59", "{value}{name}{alt}", "{",
                              "http://h/{value}?{name}", "a/b", "event", "set", "web", "wait", "value", "press", "time", "sun",
                              "x\xC3", "00124B0000000002", "00124B000000000A", "0x0000", "0xFFFF", "0x12345", "Power", "Dimmer", "HueSat", "rise", "set"};
    switch (rand() % 8) {
    case 0:
        return cJSON_CreateNull();
    case 1:
        return cJSON_CreateBool(rand() % 2);
    case 2:
        return cJSON_CreateArray();
    case 3:
        return cJSON_CreateObject();
    case 4:
        if (rand() % 20 == 0) {
            char *t = malloc(3001);
            memset(t, "{a/"[rand() % 3], 3000);
            t[3000] = 0;
            cJSON *s = cJSON_CreateString(t);
            free(t);
            return s;
        }
        return cJSON_CreateString(T[(size_t)rand() % (sizeof(T) / sizeof(T[0]))]);
    case 5:
        return cJSON_CreateString(T[(size_t)rand() % (sizeof(T) / sizeof(T[0]))]);
    default:
        return cJSON_CreateNumber(N[(size_t)rand() % (sizeof(N) / sizeof(N[0]))]);
    }
}

static int spoil(cJSON *o, int one_in)
{
    int n = 0;
    for (cJSON *x = o->child, *next; x; x = next) {
        next = x->next;
        if (rand() % one_in) {
            n += spoil(x, one_in);
        } else if (rand() % 4 == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(o, x));
            n++;
        } else {
            cJSON *y = odd();
            if (x->string) {
                y->string = strdup(x->string);
            }
            cJSON_ReplaceItemViaPointer(o, x, y);
            n++;
        }
    }
    return n;
}
