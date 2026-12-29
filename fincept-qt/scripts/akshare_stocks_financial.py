#!/usr/bin/env python3
"""
AKShare Stocks Financial Data Wrapper (Batch 3)
Provides access to financial statements, analysis, and reports
~50 endpoints
"""

import sys
import json
import time
from datetime import datetime

# safe_call: one akshare call -> {success, data, columns, count} or a plain-English error.
# run_endpoint_table: the CLI (get_all_endpoints / <endpoint> [field=value ...]) printing one
# JSON line through fincept_json (NaN -> null) with akshare's own prints kept off stdout.
from akshare_screen_args import (between_dates, last_filed_period, recent_period_ends, run_endpoint_table,
                                 safe_call)

try:
    import akshare as ak
    import pandas as pd
except ImportError as e:
    print(json.dumps({
        "success": False,
        "error": f"Missing dependency: {e}",
        "data": []
    }))
    sys.exit(1)


# ==================== BALANCE SHEET ====================

def get_stock_balance_sheet_by_report_em(symbol="SH600519"):
    """Get balance sheet by report (EastMoney)"""
    return safe_call(ak.stock_balance_sheet_by_report_em, symbol=symbol)

def get_stock_balance_sheet_by_yearly_em(symbol="SH600519"):
    """Get balance sheet by yearly (EastMoney)"""
    return safe_call(ak.stock_balance_sheet_by_yearly_em, symbol=symbol)

def get_stock_balance_sheet_by_report_delisted_em(symbol="SH600432"):
    """Get delisted company balance sheet"""
    return safe_call(ak.stock_balance_sheet_by_report_delisted_em, symbol=symbol)

def get_stock_zcfz_em(date=last_filed_period()):
    """Get balance sheet data (EastMoney)"""
    return safe_call(ak.stock_zcfz_em, date=date)

def get_stock_zcfz_bj_em(date=last_filed_period()):
    """Get Beijing exchange balance sheet"""
    return safe_call(ak.stock_zcfz_bj_em, date=date)


# ==================== INCOME STATEMENT ====================

def get_stock_profit_sheet_by_report_em(symbol="SH600519"):
    """Get profit sheet by report (EastMoney)"""
    return safe_call(ak.stock_profit_sheet_by_report_em, symbol=symbol)

def get_stock_profit_sheet_by_yearly_em(symbol="SH600519"):
    """Get profit sheet by yearly (EastMoney)"""
    return safe_call(ak.stock_profit_sheet_by_yearly_em, symbol=symbol)

def get_stock_profit_sheet_by_quarterly_em(symbol="SH600519"):
    """Get profit sheet by quarterly (EastMoney)"""
    return safe_call(ak.stock_profit_sheet_by_quarterly_em, symbol=symbol)

def get_stock_profit_sheet_by_report_delisted_em(symbol="SH600432"):
    """Get delisted company profit sheet"""
    return safe_call(ak.stock_profit_sheet_by_report_delisted_em, symbol=symbol)

def get_stock_lrb_em(date=last_filed_period()):
    """Get income statement data (EastMoney)"""
    return safe_call(ak.stock_lrb_em, date=date)


# ==================== CASH FLOW ====================

def get_stock_cash_flow_sheet_by_report_em(symbol="SH600519"):
    """Get cash flow sheet by report (EastMoney)"""
    return safe_call(ak.stock_cash_flow_sheet_by_report_em, symbol=symbol)

def get_stock_cash_flow_sheet_by_yearly_em(symbol="SH600519"):
    """Get cash flow sheet by yearly (EastMoney)"""
    return safe_call(ak.stock_cash_flow_sheet_by_yearly_em, symbol=symbol)

def get_stock_cash_flow_sheet_by_quarterly_em(symbol="SH600519"):
    """Get cash flow sheet by quarterly (EastMoney)"""
    return safe_call(ak.stock_cash_flow_sheet_by_quarterly_em, symbol=symbol)

def get_stock_cash_flow_sheet_by_report_delisted_em(symbol="SH600432"):
    """Get delisted company cash flow"""
    return safe_call(ak.stock_cash_flow_sheet_by_report_delisted_em, symbol=symbol)

def get_stock_xjll_em(date=last_filed_period()):
    """Get cash flow data (EastMoney)"""
    return safe_call(ak.stock_xjll_em, date=date)


# ==================== FINANCIAL ANALYSIS ====================

def get_stock_financial_analysis_indicator(symbol="600519", start_year="2020"):
    """Get financial analysis indicators"""
    return safe_call(ak.stock_financial_analysis_indicator, symbol=symbol, start_year=start_year)

def get_stock_financial_analysis_indicator_em(symbol="600519"):
    """Get financial analysis indicators (EastMoney)"""
    return safe_call(ak.stock_financial_analysis_indicator_em, symbol=symbol)

def get_stock_financial_abstract(symbol="600519"):
    """Get financial abstract"""
    return safe_call(ak.stock_financial_abstract, symbol=symbol)

def get_stock_financial_abstract_ths(symbol="600519", indicator="按报告期"):
    """Get financial abstract (THS)"""
    return safe_call(ak.stock_financial_abstract_ths, symbol=symbol, indicator=indicator)

def get_stock_financial_report_sina(stock="sh600519", symbol="资产负债表"):
    """Get financial report (Sina)"""
    return safe_call(ak.stock_financial_report_sina, stock=stock, symbol=symbol)


# ==================== HK FINANCIAL ====================

def get_stock_financial_hk_report_em(stock="00700", symbol="资产负债表", indicator="年度"):
    """HK financial statement (EastMoney): symbol 资产负债表/利润表/现金流量表, indicator 年度/报告期"""
    return safe_call(ak.stock_financial_hk_report_em, stock=stock, symbol=symbol, indicator=indicator)

def get_stock_financial_hk_analysis_indicator_em(symbol="00700"):
    """Get HK financial analysis indicators (EastMoney)"""
    return safe_call(ak.stock_financial_hk_analysis_indicator_em, symbol=symbol)

def get_stock_hk_financial_indicator_em(symbol="00700"):
    """Get HK financial indicators (EastMoney)"""
    return safe_call(ak.stock_hk_financial_indicator_em, symbol=symbol)


# ==================== US FINANCIAL ====================

def get_stock_financial_us_report_em(stock="AAPL", symbol="资产负债表", indicator="年报"):
    """US financial statement (EastMoney): symbol 资产负债表/综合损益表/现金流量表, indicator 年报/单季报/累计季报"""
    return safe_call(ak.stock_financial_us_report_em, stock=stock, symbol=symbol, indicator=indicator)

def get_stock_financial_us_analysis_indicator_em(symbol="AAPL"):
    """Get US financial analysis indicators (EastMoney)"""
    return safe_call(ak.stock_financial_us_analysis_indicator_em, symbol=symbol)


# ==================== THS FINANCIAL ====================

def get_stock_financial_benefit_ths(symbol="600519", indicator="按报告期"):
    """Get financial benefit (THS)"""
    return safe_call(ak.stock_financial_benefit_ths, symbol=symbol, indicator=indicator)

def get_stock_financial_cash_ths(symbol="600519", indicator="按报告期"):
    """Get financial cash (THS)"""
    return safe_call(ak.stock_financial_cash_ths, symbol=symbol, indicator=indicator)

def get_stock_financial_debt_ths(symbol="600519", indicator="按报告期"):
    """Get financial debt (THS)"""
    return safe_call(ak.stock_financial_debt_ths, symbol=symbol, indicator=indicator)


# ==================== EARNINGS ====================

def get_stock_yjbb_em(date=last_filed_period()):
    """Get earnings report (EastMoney)"""
    return safe_call(ak.stock_yjbb_em, date=date)

def get_stock_yjkb_em(date=last_filed_period()):
    """Get earnings express (EastMoney)"""
    return safe_call(ak.stock_yjkb_em, date=date)

def get_stock_yjyg_em(date=last_filed_period()):
    """Get earnings forecast (EastMoney)"""
    return safe_call(ak.stock_yjyg_em, date=date)


# ==================== PROFIT FORECAST ====================

def get_stock_profit_forecast_em(symbol="000001"):
    """Get profit forecast (EastMoney)"""
    return safe_call(ak.stock_profit_forecast_em, symbol=symbol)

def get_stock_profit_forecast_ths(symbol="000001"):
    """Get profit forecast (THS)"""
    return safe_call(ak.stock_profit_forecast_ths, symbol=symbol)

def get_stock_hk_profit_forecast_et(symbol="00700"):
    """Get HK profit forecast"""
    return safe_call(ak.stock_hk_profit_forecast_et, symbol=symbol)


# ==================== DIVIDEND ====================

def get_stock_dividend_cninfo(symbol="000001", start_date="", end_date=""):
    """Dividend history of one stock (CNINFO); START/END narrow it by announcement date"""
    return safe_call(lambda: between_dates(ak.stock_dividend_cninfo(symbol=symbol), start_date, end_date))

def get_stock_history_dividend():
    """Dividend summary of every listed stock (akshare no longer filters by stock)"""
    return safe_call(ak.stock_history_dividend)

def get_stock_history_dividend_detail(symbol="000001", indicator="分红", date=""):
    """Get dividend history detail"""
    return safe_call(ak.stock_history_dividend_detail, symbol=symbol, indicator=indicator, date=date)

def get_stock_fhps_em(date=recent_period_ends((12,), 1)[0]):
    """Get dividend/bonus data (EastMoney)"""
    return safe_call(ak.stock_fhps_em, date=date)

def get_stock_fhps_detail_em(symbol="000001"):
    """Get dividend/bonus detail (EastMoney)"""
    return safe_call(ak.stock_fhps_detail_em, symbol=symbol)

def get_stock_fhps_detail_ths(symbol="000001"):
    """Get dividend/bonus detail (THS)"""
    return safe_call(ak.stock_fhps_detail_ths, symbol=symbol)

def get_stock_hk_dividend_payout_em(symbol="00700"):
    """Get HK dividend payout (EastMoney)"""
    return safe_call(ak.stock_hk_dividend_payout_em, symbol=symbol)

def get_stock_hk_fhpx_detail_ths(symbol="00700"):
    """Get HK dividend detail (THS)"""
    return safe_call(ak.stock_hk_fhpx_detail_ths, symbol=symbol)


# ==================== COMPANY PROFILE ====================

def get_stock_profile_cninfo(symbol="000001"):
    """Get company profile (CNINFO)"""
    return safe_call(ak.stock_profile_cninfo, symbol=symbol)

def get_stock_hk_company_profile_em(symbol="00700"):
    """Get HK company profile (EastMoney)"""
    return safe_call(ak.stock_hk_company_profile_em, symbol=symbol)

def get_stock_hk_security_profile_em(symbol="00700"):
    """Get HK security profile (EastMoney)"""
    return safe_call(ak.stock_hk_security_profile_em, symbol=symbol)


# ==================== ENDPOINT REGISTRY ====================

ENDPOINTS = {
    # Balance Sheet
    "stock_balance_sheet_by_report_em": {"func": get_stock_balance_sheet_by_report_em, "desc": "Balance sheet by report", "category": "Balance Sheet"},
    "stock_balance_sheet_by_yearly_em": {"func": get_stock_balance_sheet_by_yearly_em, "desc": "Balance sheet by yearly", "category": "Balance Sheet"},
    "stock_balance_sheet_by_report_delisted_em": {"func": get_stock_balance_sheet_by_report_delisted_em, "desc": "Delisted balance sheet", "category": "Balance Sheet"},
    "stock_zcfz_em": {"func": get_stock_zcfz_em, "desc": "Balance sheet data", "category": "Balance Sheet"},
    "stock_zcfz_bj_em": {"func": get_stock_zcfz_bj_em, "desc": "Beijing balance sheet", "category": "Balance Sheet"},

    # Income Statement
    "stock_profit_sheet_by_report_em": {"func": get_stock_profit_sheet_by_report_em, "desc": "Profit sheet by report", "category": "Income Statement"},
    "stock_profit_sheet_by_yearly_em": {"func": get_stock_profit_sheet_by_yearly_em, "desc": "Profit sheet by yearly", "category": "Income Statement"},
    "stock_profit_sheet_by_quarterly_em": {"func": get_stock_profit_sheet_by_quarterly_em, "desc": "Profit sheet by quarterly", "category": "Income Statement"},
    "stock_profit_sheet_by_report_delisted_em": {"func": get_stock_profit_sheet_by_report_delisted_em, "desc": "Delisted profit sheet", "category": "Income Statement"},
    "stock_lrb_em": {"func": get_stock_lrb_em, "desc": "Income statement data", "category": "Income Statement"},

    # Cash Flow
    "stock_cash_flow_sheet_by_report_em": {"func": get_stock_cash_flow_sheet_by_report_em, "desc": "Cash flow by report", "category": "Cash Flow"},
    "stock_cash_flow_sheet_by_yearly_em": {"func": get_stock_cash_flow_sheet_by_yearly_em, "desc": "Cash flow by yearly", "category": "Cash Flow"},
    "stock_cash_flow_sheet_by_quarterly_em": {"func": get_stock_cash_flow_sheet_by_quarterly_em, "desc": "Cash flow by quarterly", "category": "Cash Flow"},
    "stock_cash_flow_sheet_by_report_delisted_em": {"func": get_stock_cash_flow_sheet_by_report_delisted_em, "desc": "Delisted cash flow", "category": "Cash Flow"},
    "stock_xjll_em": {"func": get_stock_xjll_em, "desc": "Cash flow data", "category": "Cash Flow"},

    # Financial Analysis
    "stock_financial_analysis_indicator": {"func": get_stock_financial_analysis_indicator, "desc": "Financial analysis indicators", "category": "Financial Analysis"},
    "stock_financial_analysis_indicator_em": {"func": get_stock_financial_analysis_indicator_em, "desc": "Financial analysis (EastMoney)", "category": "Financial Analysis"},
    "stock_financial_abstract": {"func": get_stock_financial_abstract, "desc": "Financial abstract", "category": "Financial Analysis"},
    "stock_financial_abstract_ths": {"func": get_stock_financial_abstract_ths, "desc": "Financial abstract (THS)", "category": "Financial Analysis"},
    "stock_financial_report_sina": {"func": get_stock_financial_report_sina, "desc": "Financial report (Sina)", "category": "Financial Analysis"},

    # HK Financial
    "stock_financial_hk_report_em": {"func": get_stock_financial_hk_report_em, "desc": "HK financial report", "category": "HK Financial"},
    "stock_financial_hk_analysis_indicator_em": {"func": get_stock_financial_hk_analysis_indicator_em, "desc": "HK financial analysis", "category": "HK Financial"},
    "stock_hk_financial_indicator_em": {"func": get_stock_hk_financial_indicator_em, "desc": "HK financial indicators", "category": "HK Financial"},

    # US Financial
    "stock_financial_us_report_em": {"func": get_stock_financial_us_report_em, "desc": "US financial report", "category": "US Financial"},
    "stock_financial_us_analysis_indicator_em": {"func": get_stock_financial_us_analysis_indicator_em, "desc": "US financial analysis", "category": "US Financial"},

    # THS Financial
    "stock_financial_benefit_ths": {"func": get_stock_financial_benefit_ths, "desc": "Financial benefit (THS)", "category": "THS Financial"},
    "stock_financial_cash_ths": {"func": get_stock_financial_cash_ths, "desc": "Financial cash (THS)", "category": "THS Financial"},
    "stock_financial_debt_ths": {"func": get_stock_financial_debt_ths, "desc": "Financial debt (THS)", "category": "THS Financial"},

    # Earnings
    "stock_yjbb_em": {"func": get_stock_yjbb_em, "desc": "Earnings report", "category": "Earnings"},
    "stock_yjkb_em": {"func": get_stock_yjkb_em, "desc": "Earnings express", "category": "Earnings"},
    "stock_yjyg_em": {"func": get_stock_yjyg_em, "desc": "Earnings forecast", "category": "Earnings"},

    # Profit Forecast
    "stock_profit_forecast_em": {"func": get_stock_profit_forecast_em, "desc": "Profit forecast (EastMoney)", "category": "Profit Forecast"},
    "stock_profit_forecast_ths": {"func": get_stock_profit_forecast_ths, "desc": "Profit forecast (THS)", "category": "Profit Forecast"},
    "stock_hk_profit_forecast_et": {"func": get_stock_hk_profit_forecast_et, "desc": "HK profit forecast", "category": "Profit Forecast"},

    # Dividend
    "stock_dividend_cninfo": {"func": get_stock_dividend_cninfo, "desc": "Dividend data (CNINFO)", "category": "Dividend"},
    "stock_history_dividend": {"func": get_stock_history_dividend, "desc": "Dividend history", "category": "Dividend"},
    "stock_history_dividend_detail": {"func": get_stock_history_dividend_detail, "desc": "Dividend history detail", "category": "Dividend"},
    "stock_fhps_em": {"func": get_stock_fhps_em, "desc": "Dividend/bonus data", "category": "Dividend"},
    "stock_fhps_detail_em": {"func": get_stock_fhps_detail_em, "desc": "Dividend/bonus detail", "category": "Dividend"},
    "stock_fhps_detail_ths": {"func": get_stock_fhps_detail_ths, "desc": "Dividend detail (THS)", "category": "Dividend"},
    "stock_hk_dividend_payout_em": {"func": get_stock_hk_dividend_payout_em, "desc": "HK dividend payout", "category": "Dividend"},
    "stock_hk_fhpx_detail_ths": {"func": get_stock_hk_fhpx_detail_ths, "desc": "HK dividend detail (THS)", "category": "Dividend"},

    # Company Profile
    "stock_profile_cninfo": {"func": get_stock_profile_cninfo, "desc": "Company profile (CNINFO)", "category": "Company Profile"},
    "stock_hk_company_profile_em": {"func": get_stock_hk_company_profile_em, "desc": "HK company profile", "category": "Company Profile"},
    "stock_hk_security_profile_em": {"func": get_stock_hk_security_profile_em, "desc": "HK security profile", "category": "Company Profile"},
}


def main():
    return run_endpoint_table(ENDPOINTS)


if __name__ == "__main__":
    sys.exit(main())
