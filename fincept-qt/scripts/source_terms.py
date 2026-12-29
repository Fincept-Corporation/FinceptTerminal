"""Sources whose own terms of use forbid programs. The code for them works, but they stay off until the project has
the owner's permission: then take the name out of FORBIDDEN. Read on 28 December 2026; the table with every source
and its terms is in docs/COUNTRY_COVERAGE.md.

Sina Finance (China's statements; also behind the bundled AkShare) asks for approval of any use without naming
programs. It is on; the line "sina": ("Sina Finance", "https://corp.sina.com.cn/chn/copyright.html") turns it off.
"""

FORBIDDEN = {
    # name: who, where the rule is written
    "hkex": ("Hong Kong Exchanges (HKEX)", "https://www.hkex.com.hk/Global/Exchange/Terms-of-Use?sc_lang=en"),
    "asx": ("the Australian exchange ASX", "https://www.asx.com.au/legals/terms-of-use"),
    "euronext": ("Euronext", "https://www.euronext.com/en/terms-use"),
    "fca": ("the UK filings archive of the FCA", "https://www.fca.org.uk/legal"),
    "cfets": ("the Chinese interbank market site ChinaMoney", "https://www.chinamoney.com.cn/english/homflkdcm/"),
}


def refusal(name):
    """Why the source is not asked, as one sentence for the user; None when it may be asked."""
    who = FORBIDDEN.get(name)
    return f"The terms of use of {who[0]} do not allow programs to read this data without written permission." if who else None
