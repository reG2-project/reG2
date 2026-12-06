// port/net (port/docs/netcode.md, "Playing"): see list_json.hpp.
#include "list_json.hpp"
#include <stdlib.h>
#include <string.h>

namespace
{
const size_t kMaxGames = 256;
const size_t kMaxText = 64; // a string's bytes kept: the longest the coordinator sends is 40

// An object or an array of objects: their strings, numbers and booleans by key. Never reads past the text's end
struct Json
{
    const char* p;

    void Space()
    {
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        {
            p++;
        }
    }

    bool Take(char c)
    {
        Space();
        if (*p != c)
        {
            return false;
        }
        p++;
        return true;
    }

    bool String(std::string* out)
    {
        if (!Take('"'))
        {
            return false;
        }
        for (; *p && *p != '"'; p++)
        {
            char c = *p;
            if (*p == '\\' && p[1])
            {
                p++;
                c = *p == 'u' ? '?' : *p == 'n' || *p == 't' || *p == 'r' ? ' ' : *p;
                p += *p == 'u' ? strnlen(p + 1, 4) : 0;
            }
            if (out->size() < kMaxText)
            {
                out->push_back(c >= 0x20 && c <= 0x7E ? c : '?');
            }
        }
        return Take('"');
    }

    // An object or an array as a value, skipped whole: a later coordinator may add some
    bool Nested()
    {
        int depth = 0;
        do
        {
            if (*p == '"')
            {
                std::string ignored;
                if (!String(&ignored))
                {
                    return false;
                }
                continue;
            }
            if (!*p)
            {
                return false;
            }
            depth += *p == '{' || *p == '[' ? 1 : *p == '}' || *p == ']' ? -1 : 0;
            p++;
        } while (depth > 0);
        return true;
    }

    // One value as text: a string's contents, a number's or a literal's characters; nothing for an object or an array
    bool Value(std::string* out)
    {
        Space();
        if (*p == '"')
        {
            return String(out);
        }
        if (*p == '{' || *p == '[')
        {
            return Nested();
        }
        for (; *p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n'; p++)
        {
            if (out->size() < kMaxText)
            {
                out->push_back(*p >= 0x20 && *p <= 0x7E ? *p : '?');
            }
        }
        return !out->empty();
    }

    bool Object(net::ListedGame* g)
    {
        if (!Take('{'))
        {
            return false;
        }
        for (;;)
        {
            if (Take('}'))
            {
                return true;
            }
            std::string key, value;
            if (!String(&key) || !Take(':') || !Value(&value))
            {
                return false;
            }
            std::string* text[] = {&g->name, &g->map, &g->version, &g->code, &g->address, &g->mode};
            const char* keys[] = {"name", "map", "version", "code", "address", "mode"};
            for (int i = 0; i < 6; i++)
            {
                *text[i] = key == keys[i] ? value : *text[i];
            }
            g->players = key == "players" ? atoi(value.c_str()) : g->players;
            g->max = key == "max" ? atoi(value.c_str()) : g->max;
            g->reachable = key == "reachable" ? value == "true" : g->reachable;
            Take(',');
        }
    }
};
} // namespace

bool net::ParseListedGame(const std::string& body, ListedGame* game)
{
    Json json = {body.c_str()};
    *game = ListedGame();
    return json.Object(game);
}

bool net::ParseListedGames(const std::string& body, std::vector<ListedGame>* games)
{
    Json json = {body.c_str()};
    games->clear();
    if (!json.Take('['))
    {
        return false;
    }
    while (!json.Take(']'))
    {
        ListedGame g;
        if (!json.Object(&g))
        {
            games->clear();
            return false;
        }
        games->push_back(g);
        if (games->size() == kMaxGames)
        {
            return true;
        }
        json.Take(',');
    }
    return true;
}
