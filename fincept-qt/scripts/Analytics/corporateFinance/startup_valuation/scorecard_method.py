"""Scorecard Valuation Method"""
from typing import Dict, Any
import sys

class ScorecardMethod:
    """Scorecard (or Payne) Method for startup valuation"""

    def __init__(self, region: str = 'US'):
        self.region = region

        self.typical_pre_money_valuations = {
            'US': {'seed': 2_000_000, 'series_a': 5_000_000},
            'Europe': {'seed': 1_500_000, 'series_a': 4_000_000},
            'Asia': {'seed': 1_800_000, 'series_a': 4_500_000}
        }

        self.factor_weights = {
            'management_team': 0.30,
            'size_of_opportunity': 0.25,
            'product_technology': 0.15,
            'competitive_environment': 0.10,
            'marketing_sales_channels': 0.10,
            'need_for_additional_investment': 0.05,
            'other_factors': 0.05
        }

    def get_baseline_valuation(self, stage: str = 'seed') -> float:
        """Get baseline valuation for region and stage"""

        region_valuations = self.typical_pre_money_valuations.get(self.region, self.typical_pre_money_valuations['US'])
        return region_valuations.get(stage, region_valuations['seed'])

    def assess_factor(self, factor_name: str, comparison_score: float) -> float:
        """
        Assess factor relative to average startup

        Args:
            factor_name: Name of factor being assessed
            comparison_score: -0.5 to +0.5 (0 = average, +0.5 = way above, -0.5 = way below)

        Returns:
            Multiple of the average startup (e.g., 1.3 for 30% above average)
        """

        if factor_name not in self.factor_weights:
            raise ValueError(f"Unknown factor: {factor_name}")

        return max(0.5, min(1.5, 1 + comparison_score))

    def calculate_valuation(self, stage: str, factor_assessments: Dict[str, float],
                          custom_baseline: float = None) -> Dict[str, Any]:
        """
        Calculate valuation using scorecard method: the average pre-money valuation of similar startups,
        times the weighted average of the factors (each a multiple of the average startup)

        Args:
            stage: Funding stage ('seed', 'series_a')
            factor_assessments: Dict of factor_name -> comparison_score (-0.5 to +0.5); 0 when not given
            custom_baseline: Optional custom baseline instead of regional average

        Returns:
            Detailed valuation breakdown
        """

        unknown = [f for f in factor_assessments if f not in self.factor_weights]
        if unknown:
            raise ValueError(f"Unknown factor: {unknown[0]}")
        baseline = custom_baseline or self.get_baseline_valuation(stage)

        factor_multipliers = {}
        cumulative_multiplier = 0.0

        for factor, weight in self.factor_weights.items():
            comparison_score = factor_assessments.get(factor, 0.0)
            multiplier = self.assess_factor(factor, comparison_score)
            factor_multipliers[factor] = {
                'comparison_score': comparison_score,
                'weight': weight,
                'multiplier': multiplier
            }
            cumulative_multiplier += weight * multiplier / sum(self.factor_weights.values())

        final_valuation = baseline * cumulative_multiplier

        result = {
            'method': 'Scorecard Method',
            'baseline_valuation': baseline,
            'factor_assessments': factor_multipliers,
            'cumulative_multiplier': cumulative_multiplier,
            'final_valuation': final_valuation,
            'adjustment_pct': (cumulative_multiplier - 1) * 100
        }
        if not custom_baseline:  # what the baseline was taken from
            result.update({'region': self.region, 'stage': stage})
        return result

    def comprehensive_assessment(self, stage: str, team_strength: str, market_size: str,
                                product_strength: str, competition: str,
                                sales_traction: str) -> Dict[str, Any]:
        """
        Comprehensive assessment with simplified inputs

        Args:
            All parameters: 'weak', 'average', 'strong', 'excellent'

        Returns:
            Valuation result
        """

        strength_to_score = {
            'weak': -0.4,
            'below_average': -0.2,
            'average': 0.0,
            'above_average': 0.2,
            'strong': 0.35,
            'excellent': 0.5
        }

        assessments = {
            'management_team': strength_to_score.get(team_strength, 0),
            'size_of_opportunity': strength_to_score.get(market_size, 0),
            'product_technology': strength_to_score.get(product_strength, 0),
            'competitive_environment': strength_to_score.get(competition, 0),
            'marketing_sales_channels': strength_to_score.get(sales_traction, 0),
            'need_for_additional_investment': 0.0,
            'other_factors': 0.0
        }

        return self.calculate_valuation(stage, assessments)

    def sensitivity_analysis(self, stage: str, base_assessments: Dict[str, float],
                           variable_factor: str) -> Dict[str, Any]:
        """Run sensitivity analysis on single factor"""

        results = []

        for score in [-0.5, -0.3, -0.1, 0, 0.1, 0.3, 0.5]:
            test_assessments = base_assessments.copy()
            test_assessments[variable_factor] = score

            valuation_result = self.calculate_valuation(stage, test_assessments)

            results.append({
                'factor_score': score,
                'valuation': valuation_result['final_valuation'],
                'multiplier': valuation_result['cumulative_multiplier']
            })

        return {
            'variable_factor': variable_factor,
            'sensitivity_data': results,
            'baseline_valuation': self.get_baseline_valuation(stage)
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `scorecard_method.py calculate <flat-params-json>` (argv length 3), with the seven
# factor multipliers as a list. The native form is `scorecard stage region assessments_json [baseline]`, so a
# service-style call is translated here and then falls through to the native dispatch. Any other argv shape is untouched.
_SERVICE_COMMANDS = ("calculate",)
_SVC_FACTORS = ("management_team", "size_of_opportunity", "product_technology", "competitive_environment",
                "marketing_sales_channels", "need_for_additional_investment", "other_factors")
_SVC_STAGES = {"early": "series_a", "growth": "series_a"}  # the baseline table only has seed / series_a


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
    stage = str(p.get("stage", "seed")).strip().lower()
    stage = _SVC_STAGES.get(stage, stage)
    region = str(p.get("region", "US"))
    assessments = p.get("assessments")
    if isinstance(assessments, list):
        # Panel order matches _SVC_FACTORS; each value is a 0.5-1.5 multiplier of the average company.
        assessments = {name: float(v) for name, v in zip(_SVC_FACTORS, assessments)
                       if isinstance(v, (int, float)) and not isinstance(v, bool)}
    elif not isinstance(assessments, dict):
        assessments = {}
    baseline = p.get("baseline")
    given = [repr(float(baseline))] if isinstance(baseline, (int, float)) and not isinstance(baseline, bool) else []
    return [argv[0], "scorecard", stage, region, json.dumps(assessments)] + given
# ---- service ABI shim (MAAnalyticsService) END ----


def main():
    """CLI entry point - outputs JSON for C++ integration"""
    import json

    sys.argv = _service_argv(sys.argv)
    if len(sys.argv) < 2:
        result = {"success": False, "error": "No command specified"}
        print(json.dumps(result))
        sys.exit(1)

    command = sys.argv[1]

    try:
        if command == "scorecard":
            if len(sys.argv) < 5:
                raise ValueError("Stage, region, and factor assessments required")
            stage = sys.argv[2]
            region = sys.argv[3]
            factor_assessments = json.loads(sys.argv[4])

            scorecard = ScorecardMethod(region={'europe': 'Europe', 'asia': 'Asia'}.get(region.lower(), 'US'))
            # Map all frontend key variants to internal scorecard factor names
            key_map = {
                # management team
                'team': 'management_team', 'management_team': 'management_team',
                'quality_team': 'management_team', 'team_strength': 'management_team',
                # market size
                'market_size': 'size_of_opportunity', 'market_opportunity': 'size_of_opportunity',
                'size_of_opportunity': 'size_of_opportunity',
                # product
                'product': 'product_technology', 'product_technology': 'product_technology',
                'product_strength': 'product_technology',
                # competitive
                'competitive': 'competitive_environment', 'competitive_environment': 'competitive_environment',
                'competition': 'competitive_environment',
                # marketing
                'marketing': 'marketing_sales_channels', 'marketing_channels': 'marketing_sales_channels',
                'sales_channels': 'marketing_sales_channels', 'marketing_sales_channels': 'marketing_sales_channels',
                # need for investment
                'need_for_funding': 'need_for_additional_investment',
                'need_for_investment': 'need_for_additional_investment',
                'need_for_additional_investment': 'need_for_additional_investment',
                # other
                'other': 'other_factors', 'other_factors': 'other_factors',
            }
            mapped = {}
            for k, v in factor_assessments.items():
                internal_key = key_map.get(k)
                if internal_key:
                    # Frontend sends multipliers (0.5-1.5); convert to comparison scores (-0.5 to +0.5)
                    # If value > 1.1 or < 0.9 it's clearly a multiplier, otherwise treat as comparison score
                    val = float(v)
                    if val >= 0.5 or val < -0.5:
                        # It's a multiplier (e.g. 1.2 = 20% above avg) → comparison score = (val - 1.0) * 0.5 / 0.5 → clamped
                        mapped[internal_key] = max(-0.5, min(0.5, (val - 1.0)))
                    else:
                        # Already a comparison score (-0.5 to +0.5)
                        mapped[internal_key] = val
            # Fill any missing required factors with 0 (average)
            for factor in scorecard.factor_weights:
                if factor not in mapped:
                    mapped[factor] = 0.0
            baseline = float(sys.argv[5]) if len(sys.argv) > 5 else None
            if baseline is not None and not baseline > 0:
                raise ValueError("Enter the average pre-money valuation of similar startups")
            valuation = scorecard.calculate_valuation(stage=stage, factor_assessments=mapped, custom_baseline=baseline)

            result = {"success": True, "data": valuation}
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
