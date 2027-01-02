"""Collects Taiwan and Hong Kong place names from open government data and
writes them as a word list for the dictionary.

    python tools/prepare-places.py [--out data/corpus] [--cache data/corpus/download]

Output:

    places.txt         one "name<TAB>weight" per line, the format of
                       ncj-dictbuild --extra-words
    places-sources.md  where every file came from and under which licence;
                       the same text is put into SOURCES.md

The weight is a tier, not a measured frequency: 3000 for counties, districts
and railway stations, 1000 for towns, estates and gazetteer names, 300 for
villages, streets and bus stops. A name found in several files gets its
highest tier. Single buildings and the blocks of an estate are left out.

Sources (attribution-only licences):

  * Taiwan (政府資料開放授權條款 第1版): village boundaries of the National
    Land Surveying and Mapping Center (county, town and village names),
    Chunghwa Post's street name list, Taiwan Railway and Taipei Metro stations.
  * Hong Kong (DATA.GOV.HK terms): the Lands Department's place names, MTR and
    Light Rail stations, KMB bus stops, Housing Authority estates, courts and
    shopping centres, and street names from the Highways Department's lamp
    post locations and from the addresses in the Rating and Valuation
    Department's names of buildings.

The files are updated by their publishers, so they are not pinned; their
SHA-256 is recorded. Only the standard library is used.
"""
import argparse
import csv
import hashlib
import html
import io
import json
import os
import re
import struct
import sys
import urllib.parse
import urllib.request
import zipfile

TW_LICENSE = "政府資料開放授權條款 第1版 (https://data.gov.tw/license), compatible with CC BY 4.0"
HK_LICENSE = "DATA.GOV.HK terms and conditions (https://data.gov.hk/en/terms-and-conditions), attribution"
CSDI = "https://portal.csdi.gov.hk/server/services/common/landsd_rcd_1648571595120_89752/MapServer/WFSServer"

# (file in the cache, URL, description, licence)
SOURCES = [
    ("tw-places/village.zip",
     "https://www.tgos.tw/tgos/VirtualDir/Product/a04697c8-64db-450a-a105-3eb471c45abd/村里界_TWD97經緯度.zip",
     "村里界圖 (內政部國土測繪中心, data.gov.tw 7438): county, town and village names", TW_LICENSE),
    ("tw-places/post-roads.ods",
     "https://www.post.gov.tw/post/download/中英文街路名稱對照檔.ods",
     "中華郵政路街中英對照文字檔 (中華郵政, data.gov.tw 152276): street names", TW_LICENSE),
    ("tw-places/tra-stations.json",
     "https://ods.railway.gov.tw/tra-ods-web/ods/download/dataResource/0518b833e8964d53bfea3f7691aea0ee",
     "臺鐵車站基本資料集 (國營臺灣鐵路, data.gov.tw 33425)", TW_LICENSE),
    ("tw-places/trtc-stations.csv",
     "https://data.taipei/api/dataset/1eefa68d-7c8d-491b-8e75-66a161947426/resource/"
     "c77e91bf-067c-475e-917b-545ff62b7d76/download",
     "臺北捷運車站資料服務 (臺北大眾捷運, data.gov.tw 131734)", TW_LICENSE),
    ("hk-places/landsd_place_name.geojson",
     CSDI + "?service=wfs&version=2.0.0&request=GetFeature&typenames=csdi:PLACE_NAME&outputFormat=GEOJSON",
     "Place Name (Lands Department, via CSDI; DATA.GOV.HK hk-landsd-openmap-landsd-geographic-name)", HK_LICENSE),
    ("hk-places/mtr_lines_and_stations.csv", "https://opendata.mtr.com.hk/data/mtr_lines_and_stations.csv",
     "MTR lines and stations (MTR Corporation, DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/light_rail_routes_and_stops.csv", "https://opendata.mtr.com.hk/data/light_rail_routes_and_stops.csv",
     "Light Rail routes and stops (MTR Corporation, DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/kmb_stop.json", "https://data.etabus.gov.hk/v1/transport/kmb/stop",
     "KMB bus stop list (The Kowloon Motor Bus Company, DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/ha-prh-estates.json",
     "https://data.housingauthority.gov.hk/psi/rest/criteriafilter/prh-estates/tc/json",
     "Location and profile of public housing estates (Hong Kong Housing Authority, DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/ha-hos-courts.json",
     "https://data.housingauthority.gov.hk/psi/rest/criteriafilter/hos-courts/tc/json",
     "Location and profile of HOS / PSPS / GSH courts (Hong Kong Housing Authority, DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/ha-shopping-centres.json",
     "https://data.housingauthority.gov.hk/psi/rest/criteriafilter/shopping-centres/tc/json",
     "Location and profile of Housing Authority shopping centres (DATA.GOV.HK)", HK_LICENSE),
    ("hk-places/lamppost_tc.csv", "https://plis.hyd.gov.hk/datagovhk/plis/lamppost_tc.csv",
     "Lamp post location data (Highways Department, DATA.GOV.HK): street names", HK_LICENSE),
    ("hk-places/rvd-bnb-u.xml", "http://www.rvd.gov.hk/datagovhk/bnb-u.xml",
     "Names of Buildings, Hong Kong Island and Kowloon (Rating and Valuation Department, DATA.GOV.HK): street names", HK_LICENSE),
    ("hk-places/rvd-bnb-nt.xml", "http://www.rvd.gov.hk/datagovhk/bnb-nt.xml",
     "Names of Buildings, New Territories (Rating and Valuation Department, DATA.GOV.HK): street names", HK_LICENSE),
]

TOP, HIGH, MID = 3000, 1000, 300
MIN_CHARS, MAX_CHARS = 2, 8  # ncj-dictbuild keeps words of up to 8 characters.
MAX_STOP_CHARS = 5  # Longer runs in a bus stop name are two names joined.
BUSY_STREET = 20  # Lamp posts; a street with this many is a main one.
SOURCES_BEGIN, SOURCES_END = "<!-- places: begin -->", "<!-- places: end -->"


def is_han(ch):
    cp = ord(ch)
    return 0x4E00 <= cp <= 0x9FFF or 0x3400 <= cp <= 0x4DBF or 0xF900 <= cp <= 0xFAFF or 0x20000 <= cp <= 0x3134F


def traditional_ok(ch):
    """Big5 or HKSCS: what Taiwan and Hong Kong text is written with."""
    try:
        ch.encode("big5hkscs")
        return True
    except UnicodeEncodeError:
        return False


def han_runs(text):
    """Runs of Han characters; brackets, digits, Latin letters and spaces split."""
    run = []
    for ch in text:
        if is_han(ch):
            run.append(ch)
        else:
            if run:
                yield "".join(run)
            run = []
    if run:
        yield "".join(run)


def fetch(url, cache_dir, name):
    path = os.path.join(cache_dir, name)
    if os.path.exists(path):
        with open(path, "rb") as f:
            return f.read()
    print(f"Downloading {url} ...", flush=True)
    quoted = urllib.parse.quote(url, safe=":/?&=%+")
    req = urllib.request.Request(quoted, headers={"User-Agent": "Mozilla/5.0 (compatible; data-fetch)"})
    with urllib.request.urlopen(req, timeout=900) as r:
        data = r.read()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return data


def dbf_records(data):
    """Rows of a dBase file (UTF-8 text fields) as dictionaries."""
    count, header_len, record_len = struct.unpack("<IHH", data[4:12])
    fields, pos = [], 32
    while data[pos] != 0x0D:
        fields.append((data[pos:pos + 11].split(b"\0")[0].decode("ascii"), data[pos + 16]))
        pos += 32
    for i in range(count):
        record = data[header_len + i * record_len:header_len + (i + 1) * record_len]
        row, at = {}, 1
        for name, length in fields:
            row[name] = record[at:at + length].decode("utf-8", "replace").strip()
            at += length
        yield row


def tw_villages(data):
    """(name, tier) from the village boundary archive's attribute table."""
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        tables = [i for i in z.infolist() if i.filename.lower().endswith(".dbf")]
        table = z.read(max(tables, key=lambda i: i.file_size))
    for row in dbf_records(table):
        county, town, village = row["COUNTYNAME"], row["TOWNNAME"], row["VILLNAME"]
        yield county, TOP
        yield county[:-1], TOP  # 臺北, 苗栗
        yield town, TOP
        if len(town) >= 3:
            yield town[:-1], HIGH  # 板橋, 礁溪
        yield village, MID


def tw_roads(data):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        content = z.read("content.xml").decode("utf-8")
    for row in re.findall(r"<table:table-row[^>]*>(.*?)</table:table-row>", content, flags=re.S):
        cell = re.search(r"<table:table-cell[^>]*>(.*?)</table:table-cell>", row, flags=re.S)
        if cell:
            yield html.unescape(re.sub(r"<[^>]+>", "", cell.group(1))), MID


def tra_stations(data):
    for station in json.loads(data.decode("utf-8-sig")):
        yield station.get("stationName", ""), TOP


def trtc_stations(data):
    for row in csv.DictReader(io.StringIO(data.decode("utf-8-sig"))):
        name = re.search(r"\{([^,}]+)", row.get("StationName", ""))
        if name:
            yield name.group(1), TOP


def hk_place_names(data):
    for feature in json.loads(data.decode("utf-8"))["features"]:
        yield feature["properties"].get("NAME_TC") or "", HIGH


def mtr_stations(data, tier):
    for row in csv.DictReader(io.StringIO(data.decode("utf-8-sig"))):
        yield row.get("Chinese Name") or "", tier


def kmb_stops(data):
    for stop in json.loads(data.decode("utf-8"))["data"]:
        for run in han_runs(stop.get("name_tc", "")):
            if len(run) <= MAX_STOP_CHARS:
                yield run, MID


def ha_estates(data, tier):
    for row in json.loads(data.decode("utf-8"))["data"]:
        row = {k.lower(): v for k, v in row.items()}
        yield row.get("estate_name") or "", tier
        district = row.get("district_name") or ""
        yield district, TOP
        if district and not district.endswith("區"):
            yield district + "區", TOP
        yield row.get("region_name") or "", TOP


def lamp_post_streets(data):
    posts, districts = {}, set()
    for row in csv.DictReader(io.StringIO(data.decode("utf-8-sig"))):
        posts[row["位置"]] = posts.get(row["位置"], 0) + 1
        districts.add(row["地區"])
    for district in districts:
        yield district, TOP
    for street, count in posts.items():
        yield street, HIGH if count >= BUSY_STREET else MID


STREET = re.compile(r"([\u4e00-\u9fff]{2,7}(?:街|道|路|里|巷|坊|徑|圍|臺|台))\s*\d")


def rvd_streets(data):
    """Street names from the addresses; the building names are not used."""
    text = data.decode("utf-8")
    for address in re.findall(r"<ChineseAddress\d>([^<]+)</", text):
        for part in html.unescape(address).split():
            street = STREET.match(part)
            if street:
                yield street.group(1), MID


def names_of(rel, data):
    if rel.endswith("village.zip"):
        return tw_villages(data)
    if rel.endswith("post-roads.ods"):
        return tw_roads(data)
    if rel.endswith("tra-stations.json"):
        return tra_stations(data)
    if rel.endswith("trtc-stations.csv"):
        return trtc_stations(data)
    if rel.endswith("landsd_place_name.geojson"):
        return hk_place_names(data)
    if rel.endswith("mtr_lines_and_stations.csv"):
        return mtr_stations(data, TOP)
    if rel.endswith("light_rail_routes_and_stops.csv"):
        return mtr_stations(data, HIGH)
    if rel.endswith("kmb_stop.json"):
        return kmb_stops(data)
    if rel.endswith("ha-prh-estates.json"):
        return ha_estates(data, HIGH)
    if rel.endswith("ha-hos-courts.json") or rel.endswith("ha-shopping-centres.json"):
        return ha_estates(data, MID)
    if rel.endswith("lamppost_tc.csv"):
        return lamp_post_streets(data)
    return rvd_streets(data)


def clean(name):
    """The name if it is one run of 2 to 8 Big5/HKSCS Han characters."""
    name = name.strip()
    if not MIN_CHARS <= len(name) <= MAX_CHARS:
        return None
    if not all(is_han(c) and traditional_ok(c) for c in name):
        return None
    return name


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap.add_argument("--out", default=os.path.join(root, "data", "corpus"))
    ap.add_argument("--cache", default=None, help="download cache (default: <out>/download)")
    args = ap.parse_args()
    cache = args.cache or os.path.join(args.out, "download")

    places = {}
    notes = [SOURCES_BEGIN, "", "## Place names (`places.txt`, from `tools/prepare-places.py`)", ""]
    for rel, url, desc, lic in SOURCES:
        data = fetch(url, cache, rel)
        taiwan = rel.startswith("tw-")
        found = 0
        for raw, tier in names_of(rel, data):
            # Taiwan writes 臺 in official names and 台 everywhere else.
            for name in {raw, raw.replace("臺", "台")} if taiwan else {raw}:
                name = clean(name)
                if name:
                    found += name not in places
                    places[name] = max(places.get(name, 0), tier)
        print(f"{rel}: {found} new names", flush=True)
        notes.append(f"- {desc} - {url}")
        notes.append(f"  - SHA-256: `{hashlib.sha256(data).hexdigest()}`; License: {lic}")
    notes += ["", "Attribution: National Land Surveying and Mapping Center, Chunghwa Post, Taiwan Railway Corporation",
              "and Taipei Rapid Transit Corporation (Taiwan); Lands Department, Highways Department, Rating and",
              "Valuation Department, Hong Kong Housing Authority, MTR Corporation and The Kowloon Motor Bus Company",
              "(DATA.GOV.HK).", "", SOURCES_END]

    with open(os.path.join(args.out, "places.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(f"{name}\t{tier}\n" for name, tier in sorted(places.items(), key=lambda p: (-p[1], p[0]))))
    block = "\n".join(notes) + "\n"
    with open(os.path.join(args.out, "places-sources.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(block)
    # SOURCES.md is written by prepare-corpus.py; keep the place names in it too.
    sources_path = os.path.join(args.out, "SOURCES.md")
    text = ""
    if os.path.exists(sources_path):
        with open(sources_path, encoding="utf-8") as f:
            text = f.read()
    if SOURCES_BEGIN in text and SOURCES_END in text:
        text = text[:text.index(SOURCES_BEGIN)] + block + text[text.index(SOURCES_END) + len(SOURCES_END):].lstrip("\n")
    else:
        text = text.rstrip("\n") + "\n\n" + block if text else block
    with open(sources_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)

    for tier in (TOP, HIGH, MID):
        print(f"weight {tier}: {sum(1 for t in places.values() if t == tier)} names")
    print(f"places: {len(places)} names")


if __name__ == "__main__":
    sys.exit(main())
