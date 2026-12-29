"""BIS statistics from the bulk files of the BIS Data Portal (https://data.bis.org/bulkdownload), for the
times when the BIS API does not answer. Not a connector itself: bis_data.py and bis_stats_data.py use it.

A "col" file has one row per series: code and name of each dimension, some notes, the series key
("Q:US:P") and one column per period.
"""
import csv
import io
import zipfile
from typing import Dict, Optional

import requests

import fincept_connector as fc

URL = "https://data.bis.org/static/bulk/{}_csv_col.zip"
PORTAL = "https://data.bis.org"
# Datasets whose file is small (under 5 MB). The files on banking and on debt securities are 40 to 120 MB.
FLOWS = {"WS_CBPOL", "WS_EER", "WS_XRU", "WS_TC", "WS_DSR", "WS_CREDIT_GAP", "WS_SPP", "WS_LONG_CPI", "WS_CPP",
         "WS_DPP", "WS_CBTA", "WS_GLI"}

session = fc.http_session()
session.headers["User-Agent"] = "Fincept-Terminal/1.0"


def parse(content: bytes, key: str = "all", start: Optional[str] = None, end: Optional[str] = None,
          last_n: Optional[int] = None) -> Dict:
    """The series of a bulk file that match an SDMX key ("Q.US+GB..A"), in the form of the API's SDMX-JSON."""
    csv.field_size_limit(10 ** 9)
    with zipfile.ZipFile(io.BytesIO(content)) as archive:
        table = csv.reader(io.StringIO(archive.read(archive.namelist()[0]).decode("utf-8-sig"), newline=""))
        head = next(table)
        body = [row for row in table if row]
    key_col = head.index("Series")
    periods = [i for i in range(key_col + 1, len(head))
               if (not start or head[i][:len(start)] >= start) and (not end or head[i][:len(end)] <= end)]
    wanted = [] if key in ("", "all") else [set(p.split("+")) if p else None for p in key.split(".")]

    n_dims = len(body[0][key_col].split(":")) if body else 0
    dims = [{"id": head[2 * d], "name": head[2 * d + 1], "values": []} for d in range(n_dims)]
    places = [{} for _ in range(n_dims)]  # code -> its place in the dimension's values
    used = {}  # column -> its place among the periods
    series = {}
    for row in body:
        codes = row[key_col].split(":")
        if len(codes) != n_dims or any(w is not None and c not in w for w, c in zip(wanted, codes)):
            continue
        cells = [(i, row[i]) for i in periods if i < len(row) and row[i] not in ("", "NaN")]
        if last_n:
            cells = cells[-last_n:]
        if not cells:
            continue
        for d, code in enumerate(codes):
            if code not in places[d]:
                places[d][code] = len(dims[d]["values"])
                dims[d]["values"].append({"id": code, "name": row[2 * d + 1]})
        series[":".join(str(places[d][c]) for d, c in enumerate(codes))] = {
            "observations": {str(used.setdefault(i, len(used))): [value] for i, value in cells}}
    times = [{"id": head[i], "name": head[i]} for i in used]
    return {"data": {"dataSets": [{"series": series}],
                     "structure": {"dimensions": {"series": dims, "observation": [{"id": "TIME_PERIOD",
                                                                                   "values": times}]}}}}


def fetch(flow: str, key: str = "all", start: Optional[str] = None, end: Optional[str] = None,
          last_n: Optional[int] = None) -> Dict:
    """parse() of the current file of `flow`. Raises requests' exceptions, or ValueError for an unreadable file."""
    response = session.get(URL.format(flow), timeout=60)
    response.raise_for_status()
    try:
        return parse(response.content, key, start, end, last_n)
    except (zipfile.BadZipFile, StopIteration) as e:
        raise ValueError(f"the BIS bulk file of {flow} could not be read: {e}")
