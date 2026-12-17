/*
    SPDX-FileCopyrightText: 2026 Morzilla

    SPDX-License-Identifier: LGPL-2.1-or-later
*/

// The texts: in English and in Italian in the code, the other languages in po/<language>.po, which are put in the programs
// (see po/README.md). The texts must be written out in the call: po/update.sh reads the source.

#pragma once

#define NG_CATALOGUE_NO_KI18N
#include "ngcatalogue.h"

namespace NgRecent
{
inline const NgCatalogue &catalogue()
{
    static const NgCatalogue texts("ng-recent", ":/ng-recent-po");
    return texts;
}

inline QString tr2(const char *english, const char *italian)
{
    return catalogue().text(english, italian);
}

/** the same, with a word on what it is about: for an English text that other languages say in two ways */
inline QString tr2c(const char *context, const char *english, const char *italian)
{
    return catalogue().text(context, english, italian);
}

/** a text that goes with a number, in the form that number asks for; "%1" is filled in by the caller */
inline QString tr2n(qint64 count, const char *one, const char *many, const char *oneItalian, const char *manyItalian)
{
    return catalogue().text(count, one, many, oneItalian, manyItalian);
}
}
