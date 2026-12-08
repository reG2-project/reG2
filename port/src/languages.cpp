#include "languages.hpp"
#include "TextTable.hpp"
#include "glyphs.hpp"
#include "kanji.hpp"
#include "registry.hpp"
#include "settings.hpp"
#include <map>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

namespace PortLanguages
{
namespace
{
// A language without its file at build time is left out (__has_embed).
#if __has_embed("../resources/translations/pl.txt")
const unsigned char kPolish[] = {
#embed "../resources/translations/pl.txt"
};
#define PORT_POLISH kPolish, sizeof(kPolish)
#else
#define PORT_POLISH NULL, 0
#endif
#if __has_embed("../resources/translations/pt_BR.txt")
const unsigned char kBrazilian[] = {
#embed "../resources/translations/pt_BR.txt"
};
#define PORT_BRAZILIAN kBrazilian, sizeof(kBrazilian)
#else
#define PORT_BRAZILIAN NULL, 0
#endif
#if __has_embed("../resources/translations/pt_PT.txt")
const unsigned char kPortuguese[] = {
#embed "../resources/translations/pt_PT.txt"
};
#define PORT_PORTUGUESE kPortuguese, sizeof(kPortuguese)
#else
#define PORT_PORTUGUESE NULL, 0
#endif

#if __has_embed("../resources/translations/nl.txt")
const unsigned char kDutch[] = {
#embed "../resources/translations/nl.txt"
};
#define PORT_DUTCH kDutch, sizeof(kDutch)
#else
#define PORT_DUTCH NULL, 0
#endif
#if __has_embed("../resources/translations/ru.txt")
const unsigned char kRussian[] = {
#embed "../resources/translations/ru.txt"
};
#define PORT_RUSSIAN kRussian, sizeof(kRussian)
#else
#define PORT_RUSSIAN NULL, 0
#endif
#if __has_embed("../resources/translations/uk.txt")
const unsigned char kUkrainian[] = {
#embed "../resources/translations/uk.txt"
};
#define PORT_UKRAINIAN kUkrainian, sizeof(kUkrainian)
#else
#define PORT_UKRAINIAN NULL, 0
#endif
#if __has_embed("../resources/translations/tr.txt")
const unsigned char kTurkish[] = {
#embed "../resources/translations/tr.txt"
};
#define PORT_TURKISH kTurkish, sizeof(kTurkish)
#else
#define PORT_TURKISH NULL, 0
#endif
#if __has_embed("../resources/translations/zh_CN.txt")
const unsigned char kChinese[] = {
#embed "../resources/translations/zh_CN.txt"
};
#define PORT_CHINESE kChinese, sizeof(kChinese)
#else
#define PORT_CHINESE NULL, 0
#endif

// The port's own menu texts and key names of each language: <code>_ui.txt, in the same format.
#if __has_embed("../resources/translations/pl_ui.txt")
const unsigned char kPolishUi[] = {
#embed "../resources/translations/pl_ui.txt"
};
#define PORT_POLISH_UI kPolishUi, sizeof(kPolishUi)
#else
#define PORT_POLISH_UI NULL, 0
#endif
#if __has_embed("../resources/translations/pt_BR_ui.txt")
const unsigned char kBrazilianUi[] = {
#embed "../resources/translations/pt_BR_ui.txt"
};
#define PORT_BRAZILIAN_UI kBrazilianUi, sizeof(kBrazilianUi)
#else
#define PORT_BRAZILIAN_UI NULL, 0
#endif
#if __has_embed("../resources/translations/pt_PT_ui.txt")
const unsigned char kPortugueseUi[] = {
#embed "../resources/translations/pt_PT_ui.txt"
};
#define PORT_PORTUGUESE_UI kPortugueseUi, sizeof(kPortugueseUi)
#else
#define PORT_PORTUGUESE_UI NULL, 0
#endif
#if __has_embed("../resources/translations/nl_ui.txt")
const unsigned char kDutchUi[] = {
#embed "../resources/translations/nl_ui.txt"
};
#define PORT_DUTCH_UI kDutchUi, sizeof(kDutchUi)
#else
#define PORT_DUTCH_UI NULL, 0
#endif
#if __has_embed("../resources/translations/ru_ui.txt")
const unsigned char kRussianUi[] = {
#embed "../resources/translations/ru_ui.txt"
};
#define PORT_RUSSIAN_UI kRussianUi, sizeof(kRussianUi)
#else
#define PORT_RUSSIAN_UI NULL, 0
#endif
#if __has_embed("../resources/translations/uk_ui.txt")
const unsigned char kUkrainianUi[] = {
#embed "../resources/translations/uk_ui.txt"
};
#define PORT_UKRAINIAN_UI kUkrainianUi, sizeof(kUkrainianUi)
#else
#define PORT_UKRAINIAN_UI NULL, 0
#endif
#if __has_embed("../resources/translations/tr_ui.txt")
const unsigned char kTurkishUi[] = {
#embed "../resources/translations/tr_ui.txt"
};
#define PORT_TURKISH_UI kTurkishUi, sizeof(kTurkishUi)
#else
#define PORT_TURKISH_UI NULL, 0
#endif
#if __has_embed("../resources/translations/zh_CN_ui.txt")
const unsigned char kChineseUi[] = {
#embed "../resources/translations/zh_CN_ui.txt"
};
#define PORT_CHINESE_UI kChineseUi, sizeof(kChineseUi)
#else
#define PORT_CHINESE_UI NULL, 0
#endif

struct BuiltIn
{
    const unsigned char* mpData;
    size_t mSize;
    const unsigned char* mpUi;
    size_t mUiSize;
};
const BuiltIn kBuiltIn[] = {{PORT_POLISH, PORT_POLISH_UI}, {PORT_BRAZILIAN, PORT_BRAZILIAN_UI}, {PORT_PORTUGUESE, PORT_PORTUGUESE_UI},
                            {PORT_DUTCH, PORT_DUTCH_UI}, {PORT_RUSSIAN, PORT_RUSSIAN_UI}, {PORT_UKRAINIAN, PORT_UKRAINIAN_UI},
                            {PORT_TURKISH, PORT_TURKISH_UI}, {PORT_CHINESE, PORT_CHINESE_UI}};

std::map<const TextTable*, std::vector<wchar_t>> sTexts;
std::map<const TextTable*, bool> sTurkish;
// Keys data\e.gxt lacks (the port's own texts): their text's start in sTexts.
std::map<const TextTable*, std::map<std::string, size_t>> sOwnKeys;
u32 sGeneration;

s32 IndexOf(const char* pCode)
{
    for (s32 i = 0; i < kLanguageCount; i++)
    {
        if (strcmp(kLanguages[i].mCode, pCode) == 0)
        {
            return i;
        }
    }
    return -1;
}

std::string FilePath(const char* pCode, const char* pSuffix = "")
{
    return std::string("translations\\") + pCode + pSuffix + ".txt";
}

bool ReadFile(const std::string& path, std::string* pOut)
{
    FILE* pFile = fopen(path.c_str(), "rb");
    if (!pFile)
    {
        return false;
    }
    char buf[65536];
    size_t n;
    pOut->clear();
    while ((n = fread(buf, 1, sizeof(buf), pFile)) > 0)
    {
        pOut->append(buf, n);
    }
    fclose(pFile);
    return true;
}

bool Text(s32 index, std::string* pOut)
{
    if (ReadFile(FilePath(kLanguages[index].mCode), pOut))
    {
        return true;
    }
    if (!kBuiltIn[index].mpData)
    {
        return false;
    }
    pOut->assign(reinterpret_cast<const char*>(kBuiltIn[index].mpData), kBuiltIn[index].mSize);
    return true;
}

// <code>_ui.txt, the same way: the game folder's first, else the built-in one; empty without either.
void UiText(s32 index, std::string* pOut)
{
    if (!ReadFile(FilePath(kLanguages[index].mCode, "_ui"), pOut))
    {
        pOut->assign(reinterpret_cast<const char*>(kBuiltIn[index].mpUi ? kBuiltIn[index].mpUi : reinterpret_cast<const unsigned char*>("")),
                     kBuiltIn[index].mUiSize);
    }
}

// The next code point of the UTF-8 text, U+FFFD for a bad sequence.
u32 Decode(const unsigned char*& p, const unsigned char* pEnd)
{
    const u32 c = *p++;
    const s32 more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (c >= 0x80 && !more)
    {
        return 0xFFFD;
    }
    u32 cp = more ? c & (0x3F >> more) : c;
    for (s32 i = 0; i < more; i++)
    {
        if (p >= pEnd || (*p & 0xC0) != 0x80)
        {
            return 0xFFFD;
        }
        cp = cp << 6 | (*p++ & 0x3F);
    }
    return cp;
}

bool IsKeyLine(const std::string& line, std::string* pKey)
{
    if (line.size() < 3 || line.size() > 9 || line[0] != '[' || line.back() != ']')
    {
        return false;
    }
    for (size_t i = 1; i + 1 < line.size(); i++)
    {
        const char c = line[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'))
        {
            return false;
        }
    }
    *pKey = line.substr(1, line.size() - 2);
    return true;
}
} // namespace

const Language kLanguages[] = {{"pl", "POLSKI"},
                               {"pt_BR", "PORTUGU\xC3\x8A" "S (BR)"},
                               {"pt_PT", "PORTUGU\xC3\x8A" "S (PT)"},
                               {"nl", "NEDERLANDS"},
                               {"ru", "\xD0\xA0\xD0\xA3\xD0\xA1\xD0\xA1\xD0\x9A\xD0\x98\xD0\x99"},
                               {"uk", "\xD0\xA3\xD0\x9A\xD0\xA0\xD0\x90\xD0\x87\xD0\x9D\xD0\xA1\xD0\xAC\xD0\x9A\xD0\x90"},
                               {"tr", "T\xC3\x9CRK\xC3\x87" "E"},
                               {"zh_CN", "CHINESE"}};
const s32 kLanguageCount = sizeof(kLanguages) / sizeof(kLanguages[0]);

bool Available(const char* pCode)
{
    return PortSettings::LanguageInstalled('e') && HasTranslation(pCode);
}

bool HasTranslation(const char* pCode)
{
    const s32 index = IndexOf(pCode);
    if (index < 0)
    {
        return false;
    }
    if (kBuiltIn[index].mpData)
    {
        return true;
    }
    FILE* pFile = fopen(FilePath(pCode).c_str(), "rb");
    if (pFile)
    {
        fclose(pFile);
    }
    return pFile != NULL;
}

const Language* Selected()
{
    char code[16] = "";
    gRegistry.Get_Option("language", reinterpret_cast<BYTE*>(code), sizeof(code));
    code[sizeof(code) - 1] = 0;
    const s32 index = IndexOf(code);
    return index >= 0 ? &kLanguages[index] : NULL;
}

size_t ToGlyphs(const TextTable* pTable, const char* pUtf8, size_t len, wchar_t* pOut, size_t outSize)
{
    const unsigned char* p = reinterpret_cast<const unsigned char*>(pUtf8);
    const unsigned char* pEnd = p + len;
    size_t n = 0;
    while (p < pEnd && n < outSize)
    {
        const u32 cp = Decode(p, pEnd);
        if (PortKanji::Active())
        {
            // The port's CJK font: every character as its own code (kanji.hpp).
            const u16 code = PortKanji::TextCode(cp);
            pOut[n++] = code ? code : '?';
            continue;
        }
        u16 glyph = PortGlyphs::FromUnicode(cp);
        if (!glyph)
        {
            // Latin-1 through the game's own map ('?' for those its fonts lack); past it, as they are.
            glyph = cp < 0x80 ? static_cast<u16>(cp) : cp < 0x100 ? pTable->RemapExtendedChar(static_cast<u16>(cp)) : cp <= 0xFFFF ? static_cast<u16>(cp) : '?';
        }
        pOut[n++] = glyph;
    }
    return n;
}

void Apply(TextTable* pTable)
{
    Free(pTable);
    const Language* pLanguage = Selected();
    std::string text, ui;
    if (!pLanguage || !Text(static_cast<s32>(pLanguage - kLanguages), &text))
    {
        return;
    }
    UiText(static_cast<s32>(pLanguage - kLanguages), &ui);
    // Each entry's key and its text's start in the buffer, the buffer filled first: it does not move after.
    std::vector<std::pair<std::string, size_t>> entries;
    std::vector<wchar_t>& buffer = sTexts[pTable];
    sTurkish[pTable] = strcmp(pLanguage->mCode, "tr") == 0;
    std::string key, body;
    bool inEntry = false;
    const auto finish = [&]()
    {
        if (!inEntry)
        {
            return;
        }
        while (!body.empty() && (body.back() == '\n' || body.back() == '\r'))
        {
            body.pop_back();
        }
        if (body.empty())
        {
            return;
        }
        const size_t start = buffer.size();
        buffer.resize(start + body.size() + 1);
        const size_t n = ToGlyphs(pTable, body.data(), body.size(), &buffer[start], body.size());
        buffer.resize(start + n);
        buffer.push_back(0);
        entries.push_back({key, start});
    };
    // Lines before a file's first key are not part of a text (a header).
    const auto parse = [&](const std::string& text)
    {
        inEntry = false;
        size_t pos = text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            end = end == std::string::npos ? text.size() : end;
            std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            std::string newKey;
            if (IsKeyLine(line, &newKey))
            {
                finish();
                key = newKey;
                body.clear();
                inEntry = true;
            }
            else if (inEntry)
            {
                body += body.empty() ? line : "\n" + line;
            }
        }
        finish();
    };
    parse(text);
    parse(ui);
    for (const auto& entry : entries)
    {
        TextKeyEntry* pEntry = static_cast<TextKeyEntry*>(
            bsearch(entry.first.c_str(), pTable->mTKey.mTKey, pTable->mTKey.mTKeyCount, sizeof(TextKeyEntry), TextTable::TKeySearch));
        if (pEntry)
        {
            pEntry->mPwstr = &buffer[entry.second];
        }
        else
        {
            sOwnKeys[pTable][entry.first] = entry.second;
        }
    }
}

void Free(const TextTable* pTable)
{
    sTexts.erase(pTable);
    sTurkish.erase(pTable);
    sOwnKeys.erase(pTable);
    sGeneration++;
}

const wchar_t* OwnText(const TextTable* pTable, const char* pKey)
{
    const auto table = sOwnKeys.find(pTable);
    if (table == sOwnKeys.end())
    {
        return NULL;
    }
    const auto entry = table->second.find(pKey);
    return entry == table->second.end() ? NULL : &sTexts[pTable][entry->second];
}

u32 Generation()
{
    return sGeneration;
}

bool Turkish(const TextTable* pTable)
{
    const auto it = sTurkish.find(pTable);
    return it != sTurkish.end() && it->second;
}

bool Translated(const TextTable* pTable)
{
    return sTexts.count(pTable) != 0;
}
} // namespace PortLanguages
