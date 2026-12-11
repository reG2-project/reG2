// The port's languages: the game's English text (data\e.gxt) with a translation over it, from
// port/resources/translations/<code>.txt (built in) or translations/<code>.txt in the game folder (read first).
// A translation is UTF-8 text: a line [KEY], then the key's text on the next lines up to the next [KEY] line,
// with the GXT's control codes as they are. A key it lacks keeps its English text.
// <code>_ui.txt (built in, or in the game folder's translations/, read first) holds the port's own menu texts in the same
// format, keys r2_NNN (PortSettings::Translate) and key names; a text with a number may list plural forms "one|few|many"
// (pl ru uk) or "one|other" (the others), see PortSettings::TranslatePlural.
#pragma once

#include "types.hpp"
#include <stddef.h>

class TextTable;

namespace PortLanguages
{
struct Language
{
    const char* mCode; // the registry's language value
    const char* mName; // UTF-8, upper case, as the menu shows it
};
extern const Language kLanguages[];
extern const s32 kLanguageCount;

// The language's translation is there, built in or in the game folder.
bool HasTranslation(const char* pCode);
// And data\e.gxt is there (looked up once).
bool Available(const char* pCode);
// The registry's language when it is one of kLanguages, else NULL.
const Language* Selected();

// UTF-8 text in the table's glyph codes: Latin-1 letters as the game's text files have them, letters the fonts lack as
// PortGlyphs's, other code points (the GXT's control codes) as they are. Returns the characters written.
size_t ToGlyphs(const TextTable* pTable, const char* pUtf8, size_t len, wchar_t* pOut, size_t outSize);

// After the table's data\e.gxt is loaded: the selected language's text over it.
void Apply(TextTable* pTable);
// The table is freed.
void Free(const TextTable* pTable);
// A key the translation has but data\e.gxt lacks (the port's own texts, <code>_ui.txt), NULL if it has none.
const wchar_t* OwnText(const TextTable* pTable, const char* pKey);
// Changes each time a table's translation is applied or freed.
u32 Generation();
// The table has a translation over it.
bool Translated(const TextTable* pTable);
// And it is Turkish: i's capital is İ.
bool Turkish(const TextTable* pTable);
} // namespace PortLanguages
