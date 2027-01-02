# Nova ChangJie

[正體中文](README.zh-TW.md)

Nova ChangJie is a free ChangJie input method for Windows 10 and 11. It brings
back the features of the old *Microsoft New ChangJie* and works natively on
Windows 11.

The installer adds two keyboards: **Nova ChangJie** (listed as
*Nova 新倉頡*) and **Nova Quick** (listed as *Nova 新速成*).

Nova ChangJie is an independent project and is not affiliated with Microsoft.

## Features

- **ChangJie and Quick:** Cangjie 5 or Cangjie 3 codes (or both together),
  and a separate Quick keyboard.
- **Sentence mode:** type a whole sentence and the characters are chosen for
  you from the context. Press ↓ to change a choice and Enter to send it.
- **Learns as you type:** characters and words you use often come first.
- **Associations:** after you type a word, likely next words are offered.
- **Prediction and wildcard:** see characters whose code starts with what you
  typed, or use `*` when you forget part of a code.
- **Privacy:** password fields get plain English input, and nothing you type
  in a private browser window is learned.
- **Simplified output:** type ChangJie and get Simplified Chinese.
- **User words:** add your own words and shortcuts.
- **Symbols and punctuation:** Chinese punctuation, full-width and half-width
  characters, and symbol codes.
- **Fits Windows 11:** follows light and dark mode, and works in browsers,
  Store apps, games and the logon screen.

## Keys

| Key | While typing a code | Otherwise |
|---|---|---|
| a–z | Add a radical | Start a code |
| Space | Finish the character (Quick does so at the second key) | Space |
| 1–9 | Pick a candidate | Digit |
| Shift+1–9 | – | Pick a suggested next word |
| ↑ ↓ | – | In a sentence: ↑ changes the character, ↓ lists the choices |
| Ctrl (tap) | – | In a sentence: left puts back the highlighted characters that changed, right changes them again |
| PgUp/PgDn | Change page | Change page of suggested next words |
| `*` or Z | Any keys (wildcard) | `*` |
| Enter | – | Send the sentence |
| Esc | Cancel | – |
| Backspace | Delete one radical | Backspace |
| Shift (tap) | Switch Chinese/English | Switch Chinese/English |
| Shift+Space | Full/half width | Full/half width |
| Ctrl+`,` `.` `;` `'` `[` `]` | Type ，。；、【】 | Type ，。；、【】 |

What Shift, ↑ ↓, Esc, Z, Ctrl+punctuation and the `` ` `` prefix key do can be changed in the settings.

## Installing

1. Download `NovaChangJie-1.0.2-x64.msi` and run it.
2. Switch to **Nova 新倉頡** (ChangJie) or **Nova 新速成** (Quick) with Win+Space.

Settings are in the Start menu under *Nova ChangJie Settings*. To uninstall,
use *Settings → Apps*.

## Building from source

With Visual Studio 2026 and the Windows 11 SDK installed:

```powershell
.\tools\fetch-data.ps1 -Neural
.\build.ps1 -Msi
```

## License

Nova ChangJie is licensed under
[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/):
you can use, change and share it with credit, but not for commercial use, and
changes must be shared under the same licence.

The dictionary and language data come from open sources, which are credited
in `DATA-LICENSES.md` and `TEXT-SOURCES.md` in the installed program:
libcangjie, McBopomofo, Mozilla Common Voice, MozTW, the
Hong Kong Cantonese Corpus, Tatoeba, Wikinews, Taiwan government open data
(data.gov.tw and the Public Policy Network Participation Platform), Taiwan's
national laws and regulations, Hong Kong e-Legislation, and CNS11643 全字庫
(Ministry of Digital Affairs, Taiwan). The icons use Noto Sans TC.

The installer also contains software from others, under their own licences and
not under the licence above: ONNX Runtime (MIT), which runs the language model,
and the Windows App SDK, C++/WinRT and the Windows Implementation Libraries,
which the settings app is built with. Their licence texts are
installed in the `lm` and `ui\licenses` folders.

No code or data from Microsoft's input methods was used.
