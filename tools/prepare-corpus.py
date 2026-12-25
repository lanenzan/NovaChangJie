"""Downloads permissively licensed Traditional Chinese text and turns it into
the training and test text used for NovaChangJie's language models.

    python tools/prepare-corpus.py [--out data/corpus] [--cache data/corpus/download]

Output (UTF-8, one phrase per line: a run of Han characters between
punctuation, i.e. what is typed as one sentence-mode composition):

    train.txt    everyday training text (minus heldout.txt)
    laws.txt     Taiwan and Hong Kong law text, each phrase once
    written.txt  modern written Chinese (news, government notices, FAQs,
                 public proposals), from optional local folders in the cache
                 (see WRITTEN_SOURCES); heldout-written.txt is kept out
                 of it for ncj-eval
    heldout.txt  everyday sentences kept out of training, for ncj-eval;
                 heldout-tw.txt / heldout-hk.txt split it by region
    words.txt    word list with frequencies (McBopomofo), for ncj-dictbuild --corpus
    essay-cantonese.txt  Cantonese word list with frequencies (rime-cantonese),
                 for words the dictionary lacks (ncj-dictbuild --extra-words)
    SOURCES.md   where every file came from and under which licence

Sources (only CC0 or attribution-only licences):

  * Common Voice sentence lists, zh-TW / zh-HK / yue (CC0 1.0), pinned to a
    commit and verified by SHA-256.
  * Taiwan: national laws and regulations, 全國法規資料庫 Open API (Ministry of
    Justice). 政府資料開放授權條款 第1版, compatible with CC BY 4.0; laws are
    also not subject to copyright (著作權法第9條).
  * Hong Kong: Hong Kong e-Legislation, current version, Traditional Chinese
    (Department of Justice via DATA.GOV.HK). DATA.GOV.HK terms: free reuse
    with attribution.
  * Cantonese: the Hong Kong Cantonese Corpus (HKCanCor, conversation and
    radio, CC BY; the copy in PyCantonese, pinned), Tatoeba's Cantonese
    sentences (CC BY 2.0 FR) and rime-cantonese's word list (CC BY 4.0, pinned).

The government files and the Tatoeba export are updated by their
publishers, so they are not pinned; their SHA-256 is recorded in SOURCES.md.

Only the standard library is used.
"""
import argparse
import csv
import hashlib
import html
import io
import json
import os
import re
import sys
import urllib.request
import zipfile

CV_COMMIT = "7aef2b5b7d712f448d896d10776d8abdf9e53b4e"
CV_BASE = f"https://raw.githubusercontent.com/common-voice/common-voice/{CV_COMMIT}/server/data/"
CV_FILES = {
    "zh-TW/sentence-collector.txt": "c85d4b4cb9f20195c015d4c74c947c520e6bdc9e50c83d75d0eaa77c67cf2e7b",
    "zh-TW/setences.txt": "7d6d591f3ac78b368f7e234c937f06e775d52dfbcf90e54fbb1476891cc046e3",
    "zh-TW/taipei_city_gov.txt": None,
    "zh-TW/chatlogs.txt": None,
    "zh-TW/lms.txt": None,
    "zh-HK/sentence-collector.txt": "0c537e9d65c1f1de10d70a1e0989d929b557628d975bf480d8b3b6fcc6291f26",
    "zh-HK/hkgov.txt": "a9430cc6e46184747b64ccc339efb4f455a0fc3888e23655aadf07d7cc0e9092",
    "zh-HK/mtr.txt": "1ff64c1dd1ae34e93aa445193bd785fe948ab9d122ad787f3813187c799bb257",
    "zh-HK/advertise.txt": None,
    "yue/sentence-collector.txt": "645d6a544634db879cef9d38e13ce58b7cef91772ba4d2ae6f6f674dbeb02a8b",
}
CV_LICENSE = "CC0 1.0 (https://github.com/common-voice/common-voice/blob/main/server/data/LICENSE)"

TW_LAW_URL = "https://law.moj.gov.tw/api/Ch/Law/JSON"
TW_LAW_LICENSE = "政府資料開放授權條款 第1版 (https://data.gov.tw/license), compatible with CC BY 4.0"

HK_LEG_URLS = [
    f"https://resource.data.one.gov.hk/doj/data/hkel_c_{part}_zh-Hant.zip"
    for part in ("leg_cap_1_cap_300", "leg_cap_301_cap_600", "leg_cap_601_cap_end", "instruments")
]
HK_LEG_LICENSE = "DATA.GOV.HK terms and conditions (https://data.gov.hk/en/terms-and-conditions), attribution"

HKCANCOR_COMMIT = "3d729c01e53f6056cb1c6c527953837e9a106147"
HKCANCOR_API = ("https://api.github.com/repos/jacksonllee/pycantonese/contents/src/pycantonese/data/hkcancor"
                f"?ref={HKCANCOR_COMMIT}")
HKCANCOR_LICENSE = ("CC BY (https://github.com/fcbond/hkcancor/blob/master/data/LICENSE); K. K. Luke and May L.Y. Wong "
                    "(2015) The Hong Kong Cantonese Corpus: Design and Uses. Journal of Chinese Linguistics Monograph "
                    "Series, 25, 312-333")

TATOEBA_URL = "https://downloads.tatoeba.org/exports/per_language/yue/yue_sentences.tsv.bz2"
TATOEBA_LICENSE = "CC BY 2.0 FR (https://tatoeba.org/en/terms_of_use), Tatoeba contributors"

RIME_CANTONESE_URL = ("https://raw.githubusercontent.com/rime/rime-cantonese/"
                      "259f0e48bba840c3a2e0d117539e96937f3d89bc/essay-cantonese.txt")
RIME_CANTONESE_SHA = "d08836175f598219f43c2f2f9e12e12711212dbefe08d57b2eddb7a9d9f22a5d"
RIME_CANTONESE_LICENSE = "CC BY 4.0 (https://github.com/rime/rime-cantonese), CanCLID"

MCBOPOMOFO_COMMIT = "18e2060dd5d0b511753ad79a8fe0d112e944f1af"
MCBOPOMOFO_URL = f"https://raw.githubusercontent.com/openvanilla/McBopomofo/{MCBOPOMOFO_COMMIT}/Source/Data/phrase.occ"
MCBOPOMOFO_SHA = "f3b52d572233ea2c0f2eac1872adfa2fbe2491d8ad051f875863217707561a0e"
MCBOPOMOFO_LICENSE = ("MIT (https://github.com/openvanilla/McBopomofo/blob/master/LICENSE.txt), Mengjuei Hsieh et al.; "
                      "phrases originally from libtabe (BSD)")

HELDOUT_PERCENT = 10  # Of the Common Voice phrases.
WRITTEN_HELDOUT_PERCENT = 1  # Of the written phrases (4 or more characters).
WRITTEN_MAX_REPEAT = 20  # Copies of one written phrase kept in written.txt.
MAX_PHRASE = 20  # Characters; longer runs are split (the IME commits at 20).


def is_han(ch):
    cp = ord(ch)
    return (
        0x4E00 <= cp <= 0x9FFF
        or 0x3400 <= cp <= 0x4DBF
        or 0xF900 <= cp <= 0xFAFF
        or 0x20000 <= cp <= 0x3134F
        or cp == 0x3007
    )


def phrases(text):
    """Runs of Han characters; anything else (punctuation, digits, Latin) splits."""
    run = []
    for ch in text:
        if is_han(ch):
            run.append(ch)
            if len(run) == MAX_PHRASE:
                yield "".join(run)
                run = []
        else:
            if run:
                yield "".join(run)
            run = []
    if run:
        yield "".join(run)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def fetch(url, cache_dir, name, expected=None):
    path = os.path.join(cache_dir, name)
    if os.path.exists(path):
        with open(path, "rb") as f:
            data = f.read()
        if expected is None or sha256(data) == expected:
            return data, path
    print(f"Downloading {url} ...", flush=True)
    req = urllib.request.Request(url, headers={"User-Agent": "NovaChangJie-corpus/1.0"})
    with urllib.request.urlopen(req, timeout=600) as r:
        data = r.read()
    if expected is not None and sha256(data) != expected:
        raise SystemExit(f"checksum mismatch for {url}")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return data, path


def tw_law_text(data):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        laws = json.loads(z.read("ChLaw.json").decode("utf-8-sig"))["Laws"]
    for law in laws:
        yield law.get("LawName", "")
        yield law.get("LawForeword", "")
        articles = law.get("LawArticles")
        if isinstance(articles, str):
            # Some dumps store the article list as a Python-style string.
            for m in re.finditer(r"'ArticleContent': '((?:[^'\\]|\\.)*)'", articles):
                yield m.group(1).replace("\\r\\n", "\n")
        elif isinstance(articles, list):
            for a in articles:
                yield a.get("ArticleContent", "")


TAG = re.compile(r"<[^>]+>")


def hk_leg_text(data):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name in z.namelist():
            if not name.endswith(".xml"):
                continue
            xml = z.read(name).decode("utf-8", errors="replace")
            # Element boundaries split phrases; the <meta> block is skipped.
            xml = re.sub(r"<meta>.*?</meta>", " ", xml, flags=re.S)
            yield TAG.sub("\n", xml)


def hkcancor_text(cache):
    """Utterances of the CHAT files; words are separated by spaces."""
    listing, _ = fetch(HKCANCOR_API, cache, "hkcancor/listing.json")
    names = sorted(x["name"] for x in json.loads(listing) if x["name"].endswith(".cha"))
    digest = hashlib.sha256()
    for name in names:
        data, _ = fetch(f"https://raw.githubusercontent.com/jacksonllee/pycantonese/{HKCANCOR_COMMIT}/"
                        f"src/pycantonese/data/hkcancor/{name}", cache, "hkcancor/" + name)
        digest.update(data)
        for line in data.decode("utf-8").splitlines():
            if line.startswith("*") and ":\t" in line:
                yield line.split(":\t", 1)[1].replace(" ", "")
    hkcancor_text.digest = digest.hexdigest()


def tatoeba_text(data):
    import bz2
    for line in bz2.decompress(data).decode("utf-8").splitlines():
        fields = line.split("\t")
        if len(fields) >= 3:
            yield fields[2]


# --- Modern written text (local folders in the download cache) ---------------
# These are read only if present; written.txt is empty otherwise.

def traditional_ok(ch):
    """Big5 or HKSCS: what Taiwan and Hong Kong text is written with."""
    try:
        ch.encode("big5hkscs")
        return True
    except UnicodeEncodeError:
        return False


def written_phrases(text):
    """phrases() of one document, or nothing if it is not Traditional Chinese."""
    text = html.unescape(TAG.sub(" ", html.unescape(text)))
    han = [c for c in text if is_han(c)]
    if not han:
        return []
    bad = sum(1 for c in han if not traditional_ok(c))
    if bad > len(han) // 100:
        return []  # Not Traditional script.
    return [p for p in phrases(text) if all(traditional_ok(c) for c in p)]


def json_strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for v in value.values():
            yield from json_strings(v)
    elif isinstance(value, list):
        for v in value:
            yield from json_strings(v)


def file_texts(name, data):
    """The text values of a CSV, JSON, XML or plain text file."""
    text = data.decode("utf-8-sig", errors="replace")
    low = name.lower()
    if low.endswith(".json"):
        try:
            yield from json_strings(json.loads(text))
        except ValueError:
            pass
    elif low.endswith(".csv"):
        for row in csv.reader(io.StringIO(text)):
            yield from row
    elif low.endswith(".xml"):
        yield from re.split(r"<[^>]+>", text)
    else:
        yield from text.splitlines()


def gov_folder_texts(folder):
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if name.upper() == "MANIFEST.JSON" or name.startswith("datagovtw_dataset") or not os.path.isfile(path):
            continue
        with open(path, "rb") as f:
            data = f.read()
        if name.endswith(".zip"):
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                for member in z.namelist():
                    yield from file_texts(member, z.read(member))
        else:
            yield from file_texts(name, data)


def moztw_texts(path):
    with zipfile.ZipFile(path) as z:
        for member in z.namelist():
            if "/zh-TW/" in member and member.endswith(".txt") and "gpt-4" not in member:
                yield from z.read(member).decode("utf-8", errors="replace").splitlines()


def join_texts(folder):
    """公共政策網路參與平臺 提點子 proposals (the proposer's name is left out)."""
    for name in sorted(os.listdir(folder)):
        if name.startswith("idea-") and name.endswith(".json"):
            with open(os.path.join(folder, name), encoding="utf-8-sig") as f:
                for idea in json.load(f):
                    for key in ("標題", "提議內容", "利益與影響"):
                        yield idea.get(key) or ""


WIKI_DROP = [re.compile(p, re.S) for p in (
    r"<!--.*?-->", r"<ref[^>]*/>", r"<ref.*?</ref>", r"\{\|.*?\|\}", r"-\{.*?\}-")]


def wikinews_texts(path):
    """Article text of a Wikinews dump; templates and markup are dropped."""
    import bz2
    import xml.etree.ElementTree as ET
    ns = None
    with bz2.open(path) as f:
        for _, el in ET.iterparse(f):
            tag = el.tag.rsplit("}", 1)[-1]
            if tag != "page":
                continue
            ns = el.find("{*}ns")
            text = el.find("{*}revision/{*}text")
            if ns is not None and ns.text == "0" and text is not None and text.text \
                    and not text.text.lstrip().upper().startswith("#REDIRECT"):
                t = text.text
                for rx in WIKI_DROP:
                    t = rx.sub(" ", t)
                while True:
                    t2 = re.sub(r"\{\{[^{}]*\}\}", " ", t)
                    if t2 == t:
                        break
                    t = t2
                t = re.sub(r"\[\[(?:[^\]|]*:[^\]]*)\]\]", " ", t)  # Files and categories.
                t = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]*)\]\]", r"\1", t)
                yield t
            el.clear()


# (folder or file in the cache, region, description, licence)
WRITTEN_SOURCES = [
    ("tw-join", "tw", "公共政策網路參與平臺 提點子, 2025-2026 (National Development Council, join.gov.tw)", TW_LAW_LICENSE),
    ("tw-text", "tw", "data.gov.tw press releases, newsletters, stories and recipes (see tw-text/MANIFEST.json)", TW_LAW_LICENSE),
    ("tw-faq", "tw", "data.gov.tw FAQ datasets (see tw-faq/MANIFEST.json)", TW_LAW_LICENSE),
    ("tw-tourism", "tw", "交通部觀光署 觀光資訊資料庫 (attractions, restaurants, events)", TW_LAW_LICENSE),
    ("moztw/cc0-sentences-master.zip", "tw", "MozTW cc0-sentences, zh-TW (without the machine-generated gpt-4.txt)",
     "CC0 1.0 (https://github.com/moztw/cc0-sentences)"),
    ("wikinews-zh/zhwikinews-latest-pages-articles.xml.bz2", "tw",
     "Chinese Wikinews, articles in Traditional script (https://zh.wikinews.org)", "CC BY 4.0, Wikinews contributors"),
]


def written_texts(rel, path):
    if rel == "tw-join":
        return join_texts(path)
    if rel.startswith("moztw/"):
        return moztw_texts(path)
    if rel.startswith("wikinews-zh/"):
        return wikinews_texts(path)
    return gov_folder_texts(path)


def main():
    root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(root, "data", "corpus"))
    ap.add_argument("--cache", default=None, help="download cache (default: <out>/download)")
    ap.add_argument("--no-laws", action="store_true", help="Common Voice only")
    args = ap.parse_args()
    cache = args.cache or os.path.join(args.out, "download")
    os.makedirs(args.out, exist_ok=True)

    notes = ["# NovaChangJie language model text", "",
             "train.txt, laws.txt and heldout.txt (and everything trained from them) are built from:", ""]
    everyday, laws = [], []  # everyday: (phrase, "tw" or "hk")

    for rel, expected in CV_FILES.items():
        data, _ = fetch(CV_BASE + rel, cache, "cv/" + rel, expected)
        region = "tw" if rel.startswith("zh-TW") else "hk"
        for line in data.decode("utf-8").splitlines():
            everyday.extend((p, region) for p in phrases(line))
        notes.append(f"- Common Voice `{rel}` - {CV_BASE + rel}")
        notes.append(f"  - SHA-256: `{sha256(data)}`; License: {CV_LICENSE}")

    for text in hkcancor_text(cache):
        everyday.extend((p, "hk") for p in phrases(text))
    notes.append(f"- Hong Kong Cantonese Corpus (HKCanCor, PyCantonese copy at {HKCANCOR_COMMIT})")
    notes.append(f"  - SHA-256 of the .cha files: `{hkcancor_text.digest}`; License: {HKCANCOR_LICENSE}")
    data, _ = fetch(TATOEBA_URL, cache, "tatoeba/yue_sentences.tsv.bz2")
    for text in tatoeba_text(data):
        everyday.extend((p, "hk") for p in phrases(text))
    notes.append(f"- Tatoeba Cantonese sentences - {TATOEBA_URL}")
    notes.append(f"  - SHA-256: `{sha256(data)}`; License: {TATOEBA_LICENSE}")
    data, _ = fetch(RIME_CANTONESE_URL, cache, "rime-cantonese/essay-cantonese.txt", RIME_CANTONESE_SHA)
    with open(os.path.join(args.out, "essay-cantonese.txt"), "wb") as f:
        f.write(data)
    notes.append(f"- rime-cantonese `essay-cantonese.txt` (word list) - {RIME_CANTONESE_URL}")
    notes.append(f"  - SHA-256: `{RIME_CANTONESE_SHA}`; License: {RIME_CANTONESE_LICENSE}")

    # Word list with frequencies for the dictionary (ncj-dictbuild --corpus).
    data, _ = fetch(MCBOPOMOFO_URL, cache, "mcbopomofo/phrase.occ", MCBOPOMOFO_SHA)
    words = {}
    for line in data.decode("utf-8").splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[1].isdigit() and int(fields[1]) > 0:
            words[fields[0]] = max(words.get(fields[0], 0), int(fields[1]))
    with open(os.path.join(args.out, "words.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(f"{w}\t{n}\n" for w, n in words.items()))
    notes.append(f"- McBopomofo `phrase.occ` (word list) - {MCBOPOMOFO_URL}")
    notes.append(f"  - SHA-256: `{MCBOPOMOFO_SHA}`; License: {MCBOPOMOFO_LICENSE}")

    if not args.no_laws:
        data, _ = fetch(TW_LAW_URL, cache, "tw/ChLaw.json.zip")
        for text in tw_law_text(data):
            laws.extend(phrases(text))
        notes.append(f"- Taiwan 全國法規資料庫 中文法規 - {TW_LAW_URL}")
        notes.append(f"  - SHA-256: `{sha256(data)}`; License: {TW_LAW_LICENSE}")
        for url in HK_LEG_URLS:
            data, _ = fetch(url, cache, "hk/" + url.rsplit("/", 1)[1])
            for text in hk_leg_text(data):
                laws.extend(phrases(text))
            notes.append(f"- Hong Kong e-Legislation - {url}")
            notes.append(f"  - SHA-256: `{sha256(data)}`; License: {HK_LEG_LICENSE}")

    # Modern written Chinese from local folders in the cache. Repeated texts
    # (boilerplate, the same release in several feeds) are kept once.
    written, text_seen = [], set()  # (phrase, region)
    for rel, region, desc, lic in WRITTEN_SOURCES:
        path = os.path.join(cache, rel)
        if not os.path.exists(path):
            continue
        before = len(written)
        for text in written_texts(rel, path):
            text = text.strip()
            key = hashlib.md5(text.encode("utf-8")).digest()
            if len(text) < 2 or key in text_seen:
                continue
            text_seen.add(key)
            written.extend((p, region) for p in written_phrases(text))
        print(f"{rel}: {len(written) - before} phrases", flush=True)
        notes.append(f"- {desc} - local folder `{rel}`")
        notes.append(f"  - License: {lic}")

    # Held-out test text: a fixed share of the everyday phrases, chosen by hash
    # so the split never changes between runs.
    heldout, seen = [], set()
    for p, region in everyday:
        if len(p) >= 2 and int(hashlib.md5(p.encode("utf-8")).hexdigest(), 16) % 100 < HELDOUT_PERCENT:
            if p not in seen:
                heldout.append((p, region))
                seen.add(p)
    held = set(seen)
    train = [p for p, _ in everyday if p not in held]
    written_held, written_held_seen = [], set()
    for p, region in written:
        if len(p) >= 4 and p not in held and p not in written_held_seen \
                and int(hashlib.md5(("w" + p).encode("utf-8")).hexdigest(), 16) % 100 < WRITTEN_HELDOUT_PERCENT:
            written_held.append((p, region))
            written_held_seen.add(p)
    # Single characters are mostly date and number fragments (年, 月, 日);
    # boilerplate (電話, 資料詳洽) is capped so it does not swamp the rest.
    written_train, written_count = [], {}
    for p, _ in written:
        if len(p) >= 2 and p not in held and p not in written_held_seen:
            written_count[p] = written_count.get(p, 0) + 1
            if written_count[p] <= WRITTEN_MAX_REPEAT:
                written_train.append(p)
    # Laws repeat boilerplate a lot; keep each law phrase once.
    law_lines, law_seen = [], set()
    for p in laws:
        if p not in held and p not in law_seen:
            law_seen.add(p)
            law_lines.append(p)

    with open(os.path.join(args.out, "train.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(train) + "\n")
    with open(os.path.join(args.out, "written.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(written_train) + "\n")
    with open(os.path.join(args.out, "heldout-written.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(p for p, _ in written_held) + "\n")
    with open(os.path.join(args.out, "laws.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(law_lines) + "\n")
    for name, keep in (("heldout.txt", ("tw", "hk")), ("heldout-tw.txt", ("tw",)), ("heldout-hk.txt", ("hk",))):
        with open(os.path.join(args.out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(p for p, region in heldout if region in keep) + "\n")
    notes += ["", "Attribution: Mozilla Common Voice contributors; Ministry of Justice, Taiwan (R.O.C.);",
              "National Development Council and other Taiwan government agencies; MozTW contributors;",
              "Wikinews contributors;",
              "Department of Justice, the Government of the Hong Kong Special Administrative Region (DATA.GOV.HK);",
              "K. K. Luke and May L.Y. Wong (HKCanCor); Tatoeba contributors; CanCLID (rime-cantonese);",
              "Mengjuei Hsieh et al. (McBopomofo) and the libtabe authors.", ""]
    with open(os.path.join(args.out, "SOURCES.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(notes) + "\n")

    print(f"train: {len(train)} phrases, {sum(len(p) for p in train)} characters")
    print(f"laws: {len(law_lines)} phrases, {sum(len(p) for p in law_lines)} characters")
    print(f"written: {len(written_train)} phrases, {sum(len(p) for p in written_train)} characters")
    print(f"heldout-written: {len(written_held)} phrases, {sum(len(p) for p, _ in written_held)} characters")
    for region in ("tw", "hk"):
        part = [p for p, r in heldout if r == region]
        print(f"heldout-{region}: {len(part)} phrases, {sum(len(p) for p in part)} characters")


if __name__ == "__main__":
    sys.exit(main())
