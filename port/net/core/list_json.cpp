// port/net (port/docs/netcode.md, "Playing"): see list_json.hpp.
#include "list_json.hpp"
#include <stdlib.h>
#include <string.h>

namespace
{
// An object or an array of flat objects: their strings, numbers and booleans by key. Never reads past the text's end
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
            if (*p == '\\' && p[1])
            {
                p++;
                out->push_back(*p == 'u' ? '?' : *p == 'n' || *p == 't' || *p == 'r' ? ' ' : *p);
                p += *p == 'u' ? strnlen(p + 1, 4) : 0;
            }
            else
            {
                out->push_back(*p);
            }
        }
        return Take('"');
    }

    // One value as text: a string's contents, a number's or a literal's characters
    bool Value(std::string* out)
    {
        Space();
        if (*p == '"')
        {
            return String(out);
        }
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n')
        {
            out->push_back(*p++);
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
            std::string* text[] = {&g->name, &g->map, &g->version, &g->code, &g->address, &g->region, &g->mode};
            const char* keys[] = {"name", "map", "version", "code", "address", "region", "mode"};
            for (int i = 0; i < 7; i++)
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
        json.Take(',');
    }
    return true;
}
