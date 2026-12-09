// port/net (port/docs/netcode.md, "Playing"): see list_json.hpp.
#include "list_json.hpp"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
const size_t kMaxGames = 256;
const size_t kMaxText = 64; // a string's bytes kept: the longest the coordinator sends is 40

// cJSON's allocations for one game, so a hostile one is refused instead of taking memory in proportion to its size
thread_local size_t tBudget;

void* Allocate(size_t size)
{
    if (size > tBudget)
    {
        return NULL;
    }
    tBudget -= size;
    return malloc(size);
}

cJSON* Parse(const char* text, size_t size, const char** end)
{
    static const bool hooked = [] {
        cJSON_Hooks hooks = {Allocate, free};
        cJSON_InitHooks(&hooks);
        return true;
    }();
    (void)hooked;
    tBudget = 1 << 20;
    return cJSON_ParseWithLengthOpts(text, size, end, 0);
}

// A string's contents, a number's or a literal's text; nothing for an object or an array. Printable and capped
std::string Text(const cJSON* value)
{
    char number[32] = "";
    const char* text = number;
    if (cJSON_IsString(value))
    {
        text = value->valuestring;
    }
    else if (cJSON_IsNumber(value))
    {
        snprintf(number, sizeof(number), "%.15g", value->valuedouble);
    }
    else if (cJSON_IsBool(value) || cJSON_IsNull(value))
    {
        text = cJSON_IsTrue(value) ? "true" : cJSON_IsFalse(value) ? "false" : "null";
    }
    std::string out;
    for (; *text && out.size() < kMaxText; text++)
    {
        out.push_back(*text >= 0x20 && *text <= 0x7E ? *text : '?');
    }
    return out;
}

int Number(const cJSON* value)
{
    return cJSON_IsNumber(value) ? value->valueint : cJSON_IsString(value) ? atoi(value->valuestring) : 0;
}

// An object's fields by key, the last of a repeated one; other keys and types are tolerated
bool Read(const cJSON* object, net::ListedGame* g)
{
    if (!cJSON_IsObject(object))
    {
        return false;
    }
    std::string* text[] = {&g->name, &g->map, &g->version, &g->code, &g->address, &g->mode};
    const char* keys[] = {"name", "map", "version", "code", "address", "mode"};
    for (const cJSON* field = object->child; field; field = field->next)
    {
        for (int i = 0; i < 6; i++)
        {
            *text[i] = strcmp(field->string, keys[i]) == 0 ? Text(field) : *text[i];
        }
        g->players = strcmp(field->string, "players") == 0 ? Number(field) : g->players;
        g->max = strcmp(field->string, "max") == 0 ? Number(field) : g->max;
        g->reachable = strcmp(field->string, "reachable") == 0 ? cJSON_IsTrue(field) || Text(field) == "true" : g->reachable;
    }
    return true;
}

const char* Space(const char* p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
    {
        p++;
    }
    return p;
}
} // namespace

bool net::ParseListedGame(const std::string& body, ListedGame* game)
{
    *game = ListedGame();
    cJSON* object = Parse(body.data(), body.size(), NULL);
    const bool ok = Read(object, game);
    cJSON_Delete(object);
    return ok;
}

// The array's games one at a time, so what follows the first 256 is never parsed
bool net::ParseListedGames(const std::string& body, std::vector<ListedGame>* games)
{
    games->clear();
    const char* end = body.data() + body.size();
    const char* p = Space(body.data(), end);
    if (p == end || *p++ != '[')
    {
        return false;
    }
    p = Space(p, end);
    if (p < end && *p == ']')
    {
        return true;
    }
    for (;;)
    {
        const char* next = NULL;
        cJSON* object = Parse(p, (size_t)(end - p), &next);
        ListedGame g;
        const bool ok = Read(object, &g);
        cJSON_Delete(object);
        if (!ok)
        {
            games->clear();
            return false;
        }
        games->push_back(g);
        p = Space(next, end);
        if (games->size() == kMaxGames || (p < end && *p == ']'))
        {
            return true;
        }
        if (p == end || *p++ != ',')
        {
            games->clear();
            return false;
        }
    }
}
