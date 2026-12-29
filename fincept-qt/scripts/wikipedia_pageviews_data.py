"""
Wikipedia Pageviews Data Fetcher
Daily/monthly page traffic for any article, top-1000 lists, project-level stats.
No API key required.

Commands (without dates: the last twelve complete months, the last month, or the day before yesterday):
  article <title> <start YYYYMMDD> <end YYYYMMDD> [project] [granularity]
  top [project] [year] [month]
  project [project] [start] [end] [granularity]
  top_by_country <country_iso2> [year] [month] [day]
  editors [project] [start] [end]
"""
import sys
import json
import requests
from typing import Dict, Any

import fincept_connector as fc

BASE_URL = "https://wikimedia.org/api/rest_v1/metrics/pageviews"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)
session.headers.update({
    "User-Agent": "FinceptTerminal/4.5 (https://finceptterminal.ai) python-requests",
    "Accept": "application/json",
})


def _make_request(endpoint: str, params: Dict = None) -> Any:
    """Make HTTP request with error handling."""
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("Wikimedia", e)}
    except ValueError:
        return {"error": "Wikimedia returned a response that is not JSON"}


def _last_month(fmt: str) -> str:
    return fc.ago(months=1, fmt=fmt)


def get_article_views(article: str, start: str, end: str, project: str = "en.wikipedia",
                      access: str = "all-access", agent: str = "all-agents", granularity: str = "daily") -> Any:
    """Get pageview counts for a specific Wikipedia article.
    article: article title (spaces become underscores, e.g. Albert_Einstein).
    start/end: YYYYMMDD format (e.g. 20240101).
    project: e.g. en.wikipedia, de.wikipedia, fr.wikipedia.
    granularity: daily or monthly.
    """
    article_enc = article.replace(" ", "_")
    endpoint = f"per-article/{project}/{access}/{agent}/{article_enc}/{granularity}/{start}/{end}"
    data = _make_request(endpoint)
    if isinstance(data, dict) and "items" in data:
        items = data["items"]
        total = sum(i.get("views", 0) for i in items)
        return {
            "article": article,
            "project": project,
            "granularity": granularity,
            "start": start,
            "end": end,
            "total_views": total,
            "data": items,
            "count": len(items),
        }
    return data


def get_top_articles(project: str = "en.wikipedia", year: str = None, month: str = None,
                     access: str = "all-access") -> Any:
    """Get top 1000 most viewed articles for a project in a given month.
    project: e.g. en.wikipedia, de.wikipedia.
    year: 4-digit year string.
    month: 2-digit month string (01-12). Without them: the last complete month.
    """
    if not year:
        year, month = _last_month("%Y"), _last_month("%m")
    month = (month or "01").zfill(2)
    endpoint = f"top/{project}/{access}/{year}/{month}/all-days"
    data = _make_request(endpoint)
    if isinstance(data, dict) and "items" in data:
        items = data["items"]
        if items and "articles" in items[0]:
            articles = items[0]["articles"]
            return {
                "project": project,
                "year": year,
                "month": month,
                "top_articles": articles[:100],
                "total_in_list": len(articles),
            }
    return data


def get_project_views(project: str = "en.wikipedia", start: str = None, end: str = None,
                      granularity: str = "monthly", access: str = "all-access") -> Any:
    """Get total pageview counts for an entire Wikimedia project (without dates: the last twelve complete months).
    granularity: daily or monthly.
    """
    start, end = start or fc.ago(months=12, fmt="%Y%m01"), end or fc.ago(fmt="%Y%m01")
    endpoint = f"aggregate/{project}/{access}/all-agents/{granularity}/{start}/{end}"
    data = _make_request(endpoint)
    if isinstance(data, dict) and "items" in data:
        items = data["items"]
        total = sum(i.get("views", 0) for i in items)
        return {
            "project": project,
            "granularity": granularity,
            "start": start,
            "end": end,
            "total_views": total,
            "data": items,
        }
    return data


def get_top_by_country(country: str, year: str = None, month: str = None, day: str = None,
                       access: str = "all-access") -> Any:
    """Get the articles most viewed from a specific country on one day, over all Wikimedia projects.
    country: ISO 3166-1 alpha-2 code (e.g. US, DE, JP, CN). Without a date: the day before yesterday.
    """
    if not (year and month and day):
        year, month, day = fc.ago(days=2).split("-")
    endpoint = f"top-per-country/{country.upper()}/{access}/{year}/{month.zfill(2)}/{day.zfill(2)}"
    data = _make_request(endpoint)
    if isinstance(data, dict) and data.get("items"):
        return {
            "country": country.upper(),
            "date": f"{year}-{month.zfill(2)}-{day.zfill(2)}",
            "note": "Views are rounded up to the next hundred by Wikimedia.",
            "data": data["items"][0].get("articles", []),
        }
    return data


def get_editors(project: str = "en.wikipedia", start: str = None, end: str = None,
                granularity: str = "monthly") -> Any:
    """Get active editor counts for a Wikimedia project (without dates: the last twelve complete months)."""
    start, end = start or fc.ago(months=12, fmt="%Y%m01"), end or fc.ago(fmt="%Y%m01")
    url = ("https://wikimedia.org/api/rest_v1/metrics/editors/aggregate/"
           f"{project}/all-editor-types/all-page-types/all-activity-levels/{granularity}/{start}/{end}")
    data = _make_request(url)
    if isinstance(data, dict) and data.get("items"):
        return {"project": project, "granularity": granularity,
                "editors": [{"date": r["timestamp"][:10], "editors": r["editors"]} for r in data["items"][0]["results"]]}
    return data


def _arg(args, index, default=None):
    """One argument; the default when it is missing or empty."""
    return args[index] if len(args) > index and args[index] else default


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided. Available: article, top, project, top_by_country, editors"}))
        return

    command = args[0]

    if command == "article":
        if len(args) < 4:
            result = {"error": "Usage: article <title> <start YYYYMMDD> <end YYYYMMDD> [project] [granularity]"}
        else:
            project = _arg(args, 4, "en.wikipedia")
            granularity = _arg(args, 5, "daily")
            result = get_article_views(args[1], args[2], args[3], project=project, granularity=granularity)
    elif command == "top":
        project = _arg(args, 1, "en.wikipedia")
        year = _arg(args, 2)
        month = _arg(args, 3)
        result = get_top_articles(project, year, month)
    elif command == "project":
        project = _arg(args, 1, "en.wikipedia")
        start = _arg(args, 2)
        end = _arg(args, 3)
        granularity = _arg(args, 4, "monthly")
        result = get_project_views(project, start, end, granularity)
    elif command == "top_by_country":
        if len(args) < 2:
            result = {"error": "Usage: top_by_country <country_iso2> [year] [month] [day]"}
        else:
            year = _arg(args, 2)
            month = _arg(args, 3)
            day = _arg(args, 4)
            result = get_top_by_country(args[1], year, month, day)
    elif command == "legacy":
        result = {"error": "Wikimedia publishes no page counts of single articles from before July 2015: use article",
                  "code": "not_supported"}
    elif command == "editors":
        project = _arg(args, 1, "en.wikipedia")
        start = _arg(args, 2)
        end = _arg(args, 3)
        result = get_editors(project, start, end)
    else:
        result = {"error": f"Unknown command: {command}. Available: article, top, project, top_by_country, editors"}

    print(json.dumps(result))


if __name__ == "__main__":
    main()
