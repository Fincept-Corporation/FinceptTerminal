"""Collar Mechanisms for Stock Deal Protection"""
from typing import Dict, Any, List, Optional
import numpy as np

class CollarType:
    FIXED = "fixed"
    FLOATING = "floating"
    SYMMETRIC = "symmetric"
    ASYMMETRIC = "asymmetric"

class CollarMechanism:
    """Analyze collar structures in stock-for-stock M&A transactions"""

    def __init__(self, announcement_price: float,
                 target_shares: float,
                 base_exchange_ratio: float):
        if not (announcement_price > 0 and base_exchange_ratio > 0):
            raise ValueError("The acquirer's price at announcement and the exchange ratio have to be above zero")
        self.announcement_price = announcement_price
        self.target_shares = target_shares
        self.base_exchange_ratio = base_exchange_ratio

    def _ratio_at(self, price: float, floor_price: Optional[float], cap_price: Optional[float]):
        """(exchange ratio, active edge or None) when the deal closes at the acquirer price `price`.

        Inside the collar the agreed ratio applies. Outside it the ratio moves, so that a target share stays
        worth what it is at the floor or at the cap: at an edge both rules give the same ratio.
        """
        if floor_price and price < floor_price:
            return self.base_exchange_ratio * floor_price / price, "floor_active"
        if cap_price and price > cap_price:
            return self.base_exchange_ratio * cap_price / price, "cap_active"
        return self.base_exchange_ratio, None

    def fixed_collar(self, floor_price: float,
                    cap_price: float,
                    price_scenarios: Optional[List[float]] = None) -> Dict[str, Any]:
        """
        Fixed collar: fixed exchange ratio inside the price band, fixed value outside it

        If acquirer price falls below floor: ratio increases (more shares)
        If acquirer price rises above cap: ratio decreases (fewer shares)
        """

        if not 0 <= floor_price < cap_price:
            raise ValueError("The price floor has to be below the price cap")

        if price_scenarios is None:
            price_scenarios = np.linspace(
                self.announcement_price * 0.7,
                self.announcement_price * 1.3,
                20
            ).tolist()

        scenarios = []

        for price in price_scenarios:
            effective_ratio, edge = self._ratio_at(price, floor_price, cap_price)
            protection_type = edge or "within_collar"

            actual_value = effective_ratio * price

            total_deal_value = actual_value * self.target_shares
            total_shares_issued = effective_ratio * self.target_shares

            scenarios.append({
                'acquirer_price': price,
                'effective_exchange_ratio': effective_ratio,
                'value_per_target_share': actual_value,
                'total_deal_value': total_deal_value,
                'shares_issued': total_shares_issued,
                'protection_active': protection_type,
                'price_change_pct': ((price - self.announcement_price) / self.announcement_price) * 100
            })

        return {
            'collar_type': 'fixed',
            'announcement_price': self.announcement_price,
            'base_exchange_ratio': self.base_exchange_ratio,
            'floor_price': floor_price,
            'cap_price': cap_price,
            'floor_pct_below': ((self.announcement_price - floor_price) / self.announcement_price) * 100,
            'cap_pct_above': ((cap_price - self.announcement_price) / self.announcement_price) * 100,
            'scenarios': scenarios,
            'value_range': {
                'min': min(s['value_per_target_share'] for s in scenarios),
                'max': max(s['value_per_target_share'] for s in scenarios),
                'base': self.base_exchange_ratio * self.announcement_price
            }
        }

    def floating_collar(self, min_exchange_ratio: float,
                       max_exchange_ratio: float,
                       price_scenarios: Optional[List[float]] = None) -> Dict[str, Any]:
        """
        Floating collar: the ratio moves to keep the agreed value, within bounds

        Min ratio: Floor on shares received (downside protection for target)
        Max ratio: Cap on shares issued (dilution protection for acquirer)
        """

        if price_scenarios is None:
            price_scenarios = np.linspace(
                self.announcement_price * 0.7,
                self.announcement_price * 1.3,
                20
            ).tolist()

        scenarios = []
        base_value = self.base_exchange_ratio * self.announcement_price

        for price in price_scenarios:
            wanted_ratio = base_value / price
            effective_ratio = min(max(wanted_ratio, min_exchange_ratio), max_exchange_ratio)
            if wanted_ratio < min_exchange_ratio:
                protection_type = "floor_active"
            elif wanted_ratio > max_exchange_ratio:
                protection_type = "cap_active"
            else:
                protection_type = "within_collar"

            value_per_share = effective_ratio * price
            total_deal_value = value_per_share * self.target_shares
            total_shares_issued = effective_ratio * self.target_shares

            scenarios.append({
                'acquirer_price': price,
                'effective_exchange_ratio': effective_ratio,
                'value_per_target_share': value_per_share,
                'total_deal_value': total_deal_value,
                'shares_issued': total_shares_issued,
                'protection_active': protection_type
            })

        return {
            'collar_type': 'floating',
            'base_exchange_ratio': self.base_exchange_ratio,
            'min_exchange_ratio': min_exchange_ratio,
            'max_exchange_ratio': max_exchange_ratio,
            'scenarios': scenarios,
            'ratio_range': {
                'min': min_exchange_ratio,
                'max': max_exchange_ratio,
                'base': self.base_exchange_ratio
            }
        }

    def asymmetric_collar(self, floor_price: Optional[float] = None,
                         cap_price: Optional[float] = None,
                         price_scenarios: Optional[List[float]] = None) -> Dict[str, Any]:
        """
        Asymmetric collar: Only floor or only cap protection

        One-sided protection for target (floor only) or acquirer (cap only)
        """

        if floor_price is None and cap_price is None:
            raise ValueError("Must specify either floor_price or cap_price")

        if price_scenarios is None:
            price_scenarios = np.linspace(
                self.announcement_price * 0.7,
                self.announcement_price * 1.3,
                20
            ).tolist()

        scenarios = []

        for price in price_scenarios:
            effective_ratio, edge = self._ratio_at(price, floor_price, cap_price)
            protection_type = edge or "no_protection"

            value_per_share = effective_ratio * price
            total_deal_value = value_per_share * self.target_shares

            scenarios.append({
                'acquirer_price': price,
                'effective_exchange_ratio': effective_ratio,
                'value_per_target_share': value_per_share,
                'total_deal_value': total_deal_value,
                'protection_active': protection_type
            })

        collar_structure = "floor_only" if floor_price and not cap_price else "cap_only"

        return {
            'collar_type': 'asymmetric',
            'collar_structure': collar_structure,
            'floor_price': floor_price,
            'cap_price': cap_price,
            'base_exchange_ratio': self.base_exchange_ratio,
            'scenarios': scenarios
        }

    def walk_away_collar(self, floor_price: float,
                        cap_price: float,
                        termination_fee: float,
                        price_scenarios: Optional[List[float]] = None) -> Dict[str, Any]:
        """
        Collar with walk-away rights if price exceeds bounds

        Either party can terminate if price outside collar bounds
        """

        if price_scenarios is None:
            price_scenarios = np.linspace(
                self.announcement_price * 0.6,
                self.announcement_price * 1.4,
                20
            ).tolist()

        scenarios = []

        for price in price_scenarios:
            if price < floor_price or price > cap_price:
                deal_proceeds = False
                value_per_share = 0
                termination_cost = termination_fee
                outcome = "walk_away_triggered"
            else:
                deal_proceeds = True
                value_per_share = self.base_exchange_ratio * price
                termination_cost = 0
                outcome = "deal_proceeds"

            scenarios.append({
                'acquirer_price': price,
                'deal_proceeds': deal_proceeds,
                'value_per_target_share': value_per_share,
                'termination_fee': termination_cost,
                'outcome': outcome
            })

        return {
            'collar_type': 'walk_away',
            'floor_price': floor_price,
            'cap_price': cap_price,
            'termination_fee': termination_fee,
            'base_exchange_ratio': self.base_exchange_ratio,
            'scenarios': scenarios,
            'deal_completion_rate': sum(1 for s in scenarios if s['deal_proceeds']) / len(scenarios) * 100
        }

    def collar_valuation_impact(self, collar_structure: Dict[str, Any],
                                volatility: float,
                                time_to_close: float) -> Dict[str, Any]:
        """Estimate collar impact on deal valuation using option pricing concepts"""

        base_value = self.base_exchange_ratio * self.announcement_price * self.target_shares

        scenarios = collar_structure.get('scenarios', [])
        if not scenarios:
            return {'error': 'No scenarios in collar structure'}

        price_changes = [s.get('price_change_pct', 0) for s in scenarios if 'price_change_pct' in s]
        values = [s['total_deal_value'] for s in scenarios]

        value_std = np.std(values)
        value_mean = np.mean(values)

        protection_scenarios = [s for s in scenarios if s.get('protection_active') not in ['within_collar', 'no_protection', None]]
        protection_value = value_mean - base_value if protection_scenarios else 0

        return {
            'base_deal_value': base_value,
            'expected_value_with_collar': value_mean,
            'value_standard_deviation': value_std,
            'collar_protection_value': protection_value,
            'coefficient_of_variation': (value_std / value_mean * 100) if value_mean > 0 else 0,
            'scenarios_with_protection': len(protection_scenarios),
            'total_scenarios': len(scenarios)
        }

    def compare_collar_structures(self, price_scenarios: List[float]) -> Dict[str, Any]:
        """Compare different collar structures"""

        no_collar = {
            'type': 'no_collar',
            'scenarios': [
                {
                    'acquirer_price': price,
                    'value_per_target_share': self.base_exchange_ratio * price,
                    'total_deal_value': self.base_exchange_ratio * price * self.target_shares
                }
                for price in price_scenarios
            ]
        }

        fixed = self.fixed_collar(
            floor_price=self.announcement_price * 0.9,
            cap_price=self.announcement_price * 1.1,
            price_scenarios=price_scenarios
        )

        floating = self.floating_collar(
            min_exchange_ratio=self.base_exchange_ratio * 0.9,
            max_exchange_ratio=self.base_exchange_ratio * 1.1,
            price_scenarios=price_scenarios
        )

        floor_only = self.asymmetric_collar(
            floor_price=self.announcement_price * 0.9,
            price_scenarios=price_scenarios
        )

        structures = {
            'no_collar': no_collar,
            'fixed_collar': fixed,
            'floating_collar': floating,
            'floor_only': floor_only
        }

        comparison = []
        for name, structure in structures.items():
            scenarios = structure.get('scenarios', [])
            values = [s['total_deal_value'] for s in scenarios]

            comparison.append({
                'structure': name,
                'mean_value': np.mean(values),
                'std_dev': np.std(values),
                'min_value': min(values),
                'max_value': max(values),
                'coefficient_of_variation': (np.std(values) / np.mean(values) * 100) if np.mean(values) > 0 else 0
            })

        return {
            'comparison': comparison,
            'structures': structures
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `collar_mechanisms.py analyze <flat-params-json>` (argv length 3). The native form
# is `collar <json>` with different key names, so a service-style call is translated here and then falls through to
# the native dispatch. Any other argv shape is untouched.
_SERVICE_COMMANDS = ("analyze",)


def _svc_num(p, *keys, default=None):
    for k in keys:
        v = p.get(k)
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            return float(v)
    return default


def _service_argv(argv):
    import json
    if len(argv) != 3 or argv[1] not in _SERVICE_COMMANDS:
        return argv
    try:
        p = json.loads(argv[2])
    except ValueError:
        return argv
    if not isinstance(p, dict):
        return argv
    floor_price = _svc_num(p, "floor_price", "collar_low", default=None)
    cap_price = _svc_num(p, "cap_price", "collar_high", default=None)
    announcement = _svc_num(p, "announcement_price", "acquirer_price", default=None)
    if announcement is None:
        announcement = (floor_price + cap_price) / 2.0 if (floor_price and cap_price) else 50.0
    mapped = {
        "announcement_price": announcement,
        # No invented share count: without one the per-scenario deal value / shares issued are left out.
        "target_shares": _svc_num(p, "target_shares", default=None),
        "base_exchange_ratio": _svc_num(p, "base_ratio", "base_exchange_ratio", "exchange_ratio", default=1.0),
        "floor_price": floor_price if floor_price is not None else announcement * 0.85,
        "cap_price": cap_price if cap_price is not None else announcement * 1.15,
    }
    return [argv[0], "collar", json.dumps(mapped)]
# ---- service ABI shim (MAAnalyticsService) END ----


def main():
    """CLI entry point - outputs JSON for C++ integration"""
    import sys
    import json

    sys.argv = _service_argv(sys.argv)
    if len(sys.argv) < 2:
        result = {"success": False, "error": "No command specified"}
        print(json.dumps(result))
        sys.exit(1)

    command = sys.argv[1]

    try:
        if command == "collar":
            if len(sys.argv) < 3:
                raise ValueError("Collar parameters required")

            # Accept either JSON dict or positional args
            try:
                params = json.loads(sys.argv[2])
                announcement_price = float(params.get('announcement_price', params.get('acquirer_price', 50.0)))
                shares_given = params.get('target_shares') is not None
                target_shares = float(params['target_shares']) if shares_given else 1.0
                base_exchange_ratio = float(params.get('base_exchange_ratio', params.get('exchange_ratio', 1.0)))
                floor_price = float(params.get('floor_price', params.get('collar_low', announcement_price * 0.85)))
                cap_price = float(params.get('cap_price', params.get('collar_high', announcement_price * 1.15)))
            except (json.JSONDecodeError, TypeError):
                if len(sys.argv) < 7:
                    raise ValueError("Announcement price, target shares, base exchange ratio, floor price, and cap price required")
                announcement_price = float(sys.argv[2])
                target_shares = float(sys.argv[3])
                shares_given = True
                base_exchange_ratio = float(sys.argv[4])
                floor_price = float(sys.argv[5])
                cap_price = float(sys.argv[6])

            collar = CollarMechanism(
                announcement_price=announcement_price,
                target_shares=target_shares,
                base_exchange_ratio=base_exchange_ratio
            )

            analysis = collar.fixed_collar(
                floor_price=floor_price,
                cap_price=cap_price
            )
            analysis['notes'] = ["Between the floor and the cap the exchange ratio is fixed. Outside, the ratio moves "
                                 "and a target share stays worth what it is at the floor or at the cap."]
            if not shares_given:
                for sc in analysis.get('scenarios', []):
                    sc.pop('total_deal_value', None)
                    sc.pop('total_shares_issued', None)
                    sc.pop('shares_issued', None)
                analysis['missing_inputs'] = ['target_shares']
                analysis['notes'].append("Total deal value and shares issued need the target's shares outstanding.")

            result = {"success": True, "data": analysis}
            print(json.dumps(result))

        else:
            result = {"success": False, "error": f"Unknown command: {command}"}
            print(json.dumps(result))
            sys.exit(1)

    except Exception as e:
        result = {"success": False, "error": str(e)}
        print(json.dumps(result))
        sys.exit(1)

if __name__ == '__main__':
    main()
