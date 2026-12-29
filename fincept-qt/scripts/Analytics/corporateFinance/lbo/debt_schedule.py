"""Debt schedule: interest, scheduled repayment and cash sweep, year by year.

CLI (python debt_schedule.py <command> <args>):
  analyze <json>  Debt Schedule tab. Keys: senior_debt + senior_rate, sub_debt + sub_rate, revolver + revolver_rate,
                  ebitda (year 1), ebitda_growth (from year 2), capex (a year), tax_rate, senior_amortization (scheduled
                  repayment a year, share of the original loan), sweep_pct (share of each year's remaining cash that
                  repays the senior loan), holding_period (years). Rates and shares are fractions.
  debt_schedule <structure_json> <cash_flows_json> [sweep]   native positional form (the cash flows are given).
"""
import sys
from pathlib import Path
from typing import Dict, Any, List

# Add Analytics path for absolute imports
analytics_path = Path(__file__).parent.parent.parent
sys.path.insert(0, str(analytics_path))

# Use absolute imports instead of relative imports
from corporateFinance.lbo.capital_structure import DebtTranche

class DebtSchedule:
    """Calculate debt amortization schedule"""

    def __init__(self, debt_tranches: List[DebtTranche]):
        self.tranches = debt_tranches

    def calculate_annual_schedule(self, fcf_projection: List[float],
                                 years: int = 7) -> Dict[str, Any]:
        """Calculate annual debt schedule with cash flow sweep"""

        schedule = {year: {} for year in range(1, years + 1)}

        tranche_balances = {t.name: t.amount for t in self.tranches}

        for year in range(1, years + 1):
            year_data = {}

            beginning_balances = {name: bal for name, bal in tranche_balances.items()}

            total_mandatory_amort = 0
            for tranche in self.tranches:
                if year <= tranche.amortization_years:
                    mandatory = min(tranche.amount * tranche.mandatory_amortization, tranche_balances[tranche.name])
                    total_mandatory_amort += mandatory
                else:
                    mandatory = 0

                year_data[f'{tranche.name}_mandatory_amort'] = mandatory

            total_interest = 0
            for tranche in self.tranches:
                outstanding = tranche_balances[tranche.name]
                interest = outstanding * tranche.interest_rate
                total_interest += interest
                year_data[f'{tranche.name}_interest'] = interest

            fcf_available = fcf_projection[year - 1] if year <= len(fcf_projection) else 0
            cash_available_for_sweep = max(0, fcf_available - total_mandatory_amort)

            total_sweep = 0
            for tranche in self.tranches:
                if tranche.sweep_percentage > 0:
                    sweep_amount = min(
                        cash_available_for_sweep * tranche.sweep_percentage,
                        tranche_balances[tranche.name] - year_data[f'{tranche.name}_mandatory_amort']
                    )
                    cash_available_for_sweep -= sweep_amount  # each amount repays debt once
                    total_sweep += sweep_amount
                    year_data[f'{tranche.name}_sweep'] = sweep_amount
                else:
                    year_data[f'{tranche.name}_sweep'] = 0

            for tranche in self.tranches:
                mandatory = year_data[f'{tranche.name}_mandatory_amort']
                sweep = year_data[f'{tranche.name}_sweep']
                total_paydown = mandatory + sweep

                new_balance = max(0, tranche_balances[tranche.name] - total_paydown)
                tranche_balances[tranche.name] = new_balance

                year_data[f'{tranche.name}_beginning'] = beginning_balances[tranche.name]
                year_data[f'{tranche.name}_ending'] = new_balance
                year_data[f'{tranche.name}_total_paydown'] = total_paydown

            year_data['total_debt_beginning'] = sum(beginning_balances.values())
            year_data['total_debt_ending'] = sum(tranche_balances.values())
            year_data['total_interest_expense'] = total_interest
            year_data['total_mandatory_amort'] = total_mandatory_amort
            year_data['total_sweep'] = total_sweep
            year_data['total_debt_paydown'] = total_mandatory_amort + total_sweep

            schedule[year] = year_data

        return schedule

    def calculate_operating_schedule(self, ebitda_projection: List[float], capex: float,
                                     tax_rate: float) -> Dict[int, Dict[str, Any]]:
        """Debt schedule from operating figures, where interest, tax and cash follow the balance of each year.

        Interest is charged on the opening balances and lowers the tax (depreciation is taken equal to capex). The
        cash left after capex, tax and interest pays the scheduled repayments, then each sweeping tranche takes its
        share of the rest; what remains stays as cash. Negative cash is a gap nothing covers: it is filled before
        anything is swept again.
        """

        balances = {t.name: t.amount for t in self.tranches}
        cash = 0.0
        schedule = {}

        for year, ebitda in enumerate(ebitda_projection, start=1):
            opening = sum(balances.values())
            interest = sum(balances[t.name] * t.interest_rate for t in self.tranches)
            taxes = max(ebitda - capex - interest, 0.0) * tax_rate
            cash_flow = ebitda - capex - taxes - interest

            mandatory = 0.0
            for t in self.tranches:
                due = min(t.amount * t.mandatory_amortization, balances[t.name]) if year <= t.amortization_years else 0.0
                balances[t.name] -= due
                mandatory += due
            excess = max(cash_flow - mandatory + min(cash, 0.0), 0.0)
            sweep = 0.0
            for t in self.tranches:
                paid = min(excess * t.sweep_percentage, balances[t.name])
                balances[t.name] -= paid
                excess -= paid
                sweep += paid
            cash += cash_flow - mandatory - sweep

            schedule[year] = {
                'ebitda': ebitda,
                'taxes': taxes,
                'cash_flow_after_interest': cash_flow,
                'total_debt_beginning': opening,
                'total_interest_expense': interest,
                'total_mandatory_amort': mandatory,
                'total_sweep': sweep,
                'total_debt_paydown': mandatory + sweep,
                'total_debt_ending': sum(balances.values()),
                'cash_ending': cash,
            }

        return schedule

    def calculate_interest_coverage(self, ebitda_projection: List[float],
                                   schedule: Dict[int, Dict[str, Any]]) -> Dict[int, float]:
        """Calculate interest coverage ratios"""

        coverage_ratios = {}

        for year, data in schedule.items():
            if year <= len(ebitda_projection):
                ebitda = ebitda_projection[year - 1]
                interest = data['total_interest_expense']

                coverage = ebitda / interest if interest > 0 else float('inf')
                coverage_ratios[year] = coverage

        return coverage_ratios

    def calculate_leverage_progression(self, ebitda_projection: List[float],
                                      schedule: Dict[int, Dict[str, Any]]) -> Dict[int, float]:
        """Calculate Debt/EBITDA progression"""

        leverage_ratios = {}

        for year, data in schedule.items():
            if year <= len(ebitda_projection):
                ebitda = ebitda_projection[year - 1]
                debt = data['total_debt_ending']

                leverage = debt / ebitda if ebitda > 0 else float('inf')
                leverage_ratios[year] = leverage

        return leverage_ratios

    def summarize_debt_paydown(self, schedule: Dict[int, Dict[str, Any]]) -> Dict[str, Any]:
        """Summarize total debt paydown"""

        initial_debt = schedule[1]['total_debt_beginning']
        final_debt = schedule[max(schedule.keys())]['total_debt_ending']

        total_paydown = initial_debt - final_debt
        paydown_pct = (total_paydown / initial_debt * 100) if initial_debt else 0

        total_interest_paid = sum(data['total_interest_expense'] for data in schedule.values())

        return {
            'initial_debt': initial_debt,
            'final_debt': final_debt,
            'total_paydown': total_paydown,
            'paydown_percentage': paydown_pct,
            'total_interest_paid': total_interest_paid
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `debt_schedule.py analyze <flat-params-json>` (argv length 3): answered here. The native
# form `debt_schedule debt_structure cash_flows [sweep]` and any other argv shape fall through to the dispatch in main().
_SERVICE_COMMANDS = ("analyze",)


def _svc_num(p, *keys, default=None):
    for k in keys:
        v = p.get(k)
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            return float(v)
    return default


def _service_result(p: Dict[str, Any]) -> Dict[str, Any]:
    ebitda = _svc_num(p, "ebitda")
    if ebitda is None:
        raise ValueError("Enter the EBITDA.")
    years = min(max(int(_svc_num(p, "years", "projection_years", "holding_period", default=7.0)), 1), 20)
    growth = _svc_num(p, "ebitda_growth", default=0.0)
    capex = _svc_num(p, "capex", default=0.0)
    tax_rate = _svc_num(p, "tax_rate", default=0.21)
    amortization = _svc_num(p, "senior_amortization", default=0.01)
    sweep = _svc_num(p, "sweep_pct", "sweep_percentage", default=0.5)

    # No maturity is modelled, so the scheduled repayment runs over the whole schedule.
    tranches = [
        DebtTranche(name="Senior", amount=_svc_num(p, "senior_debt", default=0.0),
                    interest_rate=_svc_num(p, "senior_rate", default=0.055), amortization_years=years,
                    type="Term Loan B", mandatory_amortization=amortization, sweep_percentage=sweep),
        DebtTranche(name="Subordinated", amount=_svc_num(p, "sub_debt", default=0.0),
                    interest_rate=_svc_num(p, "sub_rate", default=0.085), amortization_years=years, type="Subordinated"),
        DebtTranche(name="Revolver", amount=_svc_num(p, "revolver", default=0.0),
                    interest_rate=_svc_num(p, "revolver_rate", default=0.04), amortization_years=years, type="Revolver"),
    ]
    scheduler = DebtSchedule([t for t in tranches if t.amount > 0])
    rows = scheduler.calculate_operating_schedule([ebitda * (1.0 + growth) ** i for i in range(years)], capex, tax_rate)
    totals = scheduler.summarize_debt_paydown(rows)
    exit_cash = rows[years]["cash_ending"]

    notes = [
        "Interest is charged on the balance at the start of each year and lowers the tax; depreciation is taken equal to "
        "capex for the tax. Working capital is taken as unchanged.",
        "Only the senior loan is repaid before the exit; the subordinated debt and the revolver stay as they are.",
    ]
    short = [(year, -row["cash_ending"]) for year, row in rows.items() if row["cash_ending"] < 0]
    if short:
        notes.append("The cash does not cover interest, tax, capex and the scheduled repayment: short by {:,.0f} at the end "
                     "of year {}. No further borrowing is modelled.".format(short[0][1], short[0][0]))
    return {
        "schedule": [{
            "year": year,
            "ebitda": row["ebitda"],
            "taxes": row["taxes"],
            "cash_flow_after_interest": row["cash_flow_after_interest"],
            "opening": row["total_debt_beginning"],
            "interest": row["total_interest_expense"],
            "paydown": row["total_debt_paydown"],
            "closing": row["total_debt_ending"],
            "cash": row["cash_ending"],
        } for year, row in rows.items()],
        "summary": {
            "total_debt": totals["initial_debt"],
            "total_interest": totals["total_interest_paid"],
            "total_paydown": totals["total_paydown"],
            "exit_debt": totals["final_debt"],
            "exit_cash": exit_cash,
            "exit_net_debt": totals["final_debt"] - exit_cash,
            "paydown_percentage": totals["paydown_percentage"],
        },
        "assumptions": {
            "ebitda_growth_pct": growth * 100,
            "tax_rate_pct": tax_rate * 100,
            "senior_scheduled_repayment_pct": amortization * 100,
            "senior_cash_sweep_pct": sweep * 100,
        },
        "notes": notes,
    }


def _service_dispatch(argv) -> bool:
    import json
    if len(argv) != 3 or argv[1] not in _SERVICE_COMMANDS:
        return False
    try:
        p = json.loads(argv[2])
    except ValueError:
        return False
    if not isinstance(p, dict):
        return False
    try:
        print(json.dumps({"success": True, "data": _service_result(p)}, allow_nan=False))
    except Exception as e:
        print(json.dumps({"success": False, "error": str(e), "command": argv[1]}))
        sys.exit(1)
    return True
# ---- service ABI shim (MAAnalyticsService) END ----


def main():
    """CLI entry point - outputs JSON for C++ integration"""
    import json

    if _service_dispatch(sys.argv):
        return
    if len(sys.argv) < 2:
        result = {"success": False, "error": "No command specified. Usage: debt_schedule.py <command> [args...]"}
        print(json.dumps(result))
        sys.exit(1)

    command = sys.argv[1]

    try:
        if command == "debt_schedule":
            if len(sys.argv) < 4:
                raise ValueError("Debt structure, cash flows, and sweep percentage required")
            debt_structure = json.loads(sys.argv[2])
            cash_flows = json.loads(sys.argv[3])
            sweep_percentage = float(sys.argv[4]) if len(sys.argv) > 4 else 0.5

            from corporateFinance.lbo.capital_structure import DebtTranche

            tranches = []

            # Handle frontend format: {senior: {amount, rate, term}, subordinated: {...}, revolver: {...}}
            if isinstance(debt_structure, dict) and 'senior' in debt_structure:
                senior = debt_structure.get('senior', {})
                if senior.get('amount', 0) > 0:
                    tranches.append(DebtTranche(
                        name='Senior', amount=senior['amount'],
                        interest_rate=senior.get('rate', 0.055),
                        amortization_years=senior.get('term', 7),
                        type='Term Loan B',
                        mandatory_amortization=0.01,
                        sweep_percentage=sweep_percentage
                    ))
                sub = debt_structure.get('subordinated', {})
                if sub.get('amount', 0) > 0:
                    tranches.append(DebtTranche(
                        name='Subordinated', amount=sub['amount'],
                        interest_rate=sub.get('rate', 0.085),
                        amortization_years=sub.get('term', 10),
                        type='Subordinated',
                        mandatory_amortization=0,
                        sweep_percentage=0
                    ))
                rev = debt_structure.get('revolver', {})
                if rev.get('amount', 0) > 0:
                    tranches.append(DebtTranche(
                        name='Revolver', amount=rev['amount'],
                        interest_rate=rev.get('rate', 0.04),
                        amortization_years=5,
                        type='Revolver',
                        mandatory_amortization=0,
                        sweep_percentage=0
                    ))
            else:
                # Handle standard format: {tranches: [{name, amount, ...}]} or array
                for t in (debt_structure.get('tranches', []) if isinstance(debt_structure, dict) else debt_structure):
                    tranche = DebtTranche(
                        name=t.get('name', ''),
                        amount=t.get('amount', t.get('principal', 0)),
                        interest_rate=t.get('interest_rate', 0),
                        amortization_years=t.get('amortization_years', t.get('maturity_years', t.get('maturity', 7))),
                        type=t.get('type', t.get('tranche_type', 'Term Loan')),
                        mandatory_amortization=t.get('mandatory_amortization', t.get('mandatory_amort_pct', t.get('amortization_rate', 0))),
                        sweep_percentage=t.get('sweep_percentage', t.get('sweep_priority', 0))
                    )
                    tranches.append(tranche)

            # Handle cash flows: frontend sends {ebitda: [], capex: [], interest_paid: [], taxes: []}
            if isinstance(cash_flows, dict):
                ebitda = cash_flows.get('ebitda', [])
                capex = cash_flows.get('capex', [0] * len(ebitda))
                taxes = cash_flows.get('taxes', [0] * len(ebitda))
                interest = cash_flows.get('interest_paid', [0] * len(ebitda))
                fcf_list = [e - c - t - i for e, c, t, i in zip(ebitda, capex, taxes, interest)]
            elif isinstance(cash_flows, list):
                fcf_list = cash_flows
            else:
                fcf_list = []

            debt_sched = DebtSchedule(tranches)
            schedule = debt_sched.calculate_annual_schedule(
                fcf_list,
                years=len(fcf_list) if fcf_list else 7
            )
            raw_summary = debt_sched.summarize_debt_paydown(schedule)

            # Transform schedule dict to array with frontend-expected field names
            schedule_array = []
            for year_key in sorted(schedule.keys(), key=lambda k: int(k)):
                row = schedule[year_key]
                schedule_array.append({
                    'year': int(year_key),
                    'opening': row.get('total_debt_beginning', 0),
                    'interest': row.get('total_interest_expense', 0),
                    'paydown': row.get('total_debt_paydown', 0),
                    'closing': row.get('total_debt_ending', 0),
                })

            # Transform summary to frontend-expected field names
            summary = {
                'total_debt': raw_summary.get('initial_debt', 0),
                'total_interest': raw_summary.get('total_interest_paid', 0),
                'total_paydown': raw_summary.get('total_paydown', 0),
                'exit_debt': raw_summary.get('final_debt', 0),
                'paydown_percentage': raw_summary.get('paydown_percentage', 0),
            }

            result = {"success": True, "data": {"schedule": schedule_array, "summary": summary}}
            print(json.dumps(result))

        else:
            result = {"success": False, "error": f"Unknown command: {command}. Available: debt_schedule"}
            print(json.dumps(result))
            sys.exit(1)

    except Exception as e:
        result = {"success": False, "error": str(e), "command": command}
        print(json.dumps(result))
        sys.exit(1)

if __name__ == '__main__':
    main()
