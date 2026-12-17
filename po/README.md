# Translating ng-recent

English and Italian are written in the code. Every other language is one file here, `<language>.po` (for example `ru.po`,
`pt_BR.po`), which is put inside the programs when they are built.

Open it with [Lokalize](https://apps.kde.org/lokalize/) or [Poedit](https://poedit.net/), translate what you like and send it
as a pull request, or attach it to an issue. What is missing stays in English. If your language has no file yet, start from
`ng-recent.pot`, or run `po/update.sh ru`.

- `%1`, `%2` are filled in by the program: keep them.
- Texts with a number have a form for each plural of your language. Write `%1` in all of them.
- `msgctxt` tells what the text is about.

To try it without building again:

    mkdir -p ~/ng-locale/ru/LC_MESSAGES
    msgfmt po/ru.po -o ~/ng-locale/ru/LC_MESSAGES/ng-recent.mo
    LANGUAGE=ru LC_ALL=ru_RU.UTF-8 NG_LOCALEDIR=~/ng-locale ng-recent-list

After changing texts in the code: `po/update.sh`. How much is translated: `po/update.sh --check`.
