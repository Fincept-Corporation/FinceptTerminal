"""
AI Quant Lab - Qlib Strategy Module
Complete implementation of portfolio construction strategies including:
- TopK Dropout Strategy
- Enhanced Indexing Strategy
- Weight-Based Strategies
- Risk Parity Strategy
- Mean-Variance Optimization
"""

import importlib.util
import json
import os
import sys
from typing import Dict, List, Any, Optional, Union
import warnings
warnings.filterwarnings('ignore')

_HERE = os.path.dirname(os.path.abspath(__file__))
for _p in (_HERE, os.path.join(_HERE, '..')):
    if _p not in sys.path:
        sys.path.insert(0, _p)
import fincept_json

# Nothing below calls into qlib: the strategy configs only NAME qlib classes. Importing
# it (qlib + its backtest stack, several seconds per call) just to set this flag made
# every Strategy Builder click pay the cold start; whether it is installed is enough.
QLIB_AVAILABLE = importlib.util.find_spec("qlib") is not None

try:
    import pandas as pd
    import numpy as np
    from scipy import optimize
except ImportError:
    pd = None
    np = None


class StrategyService:
    """
    Complete strategy implementation service for portfolio construction.

    Features:
    - Multiple strategy types (TopK, Enhanced Indexing, Weight-based, Risk Parity)
    - Position sizing and risk management
    - Rebalancing logic
    - Transaction cost modeling
    - Portfolio constraints
    """

    def __init__(self):
        self.strategies = {}
        self.positions = {}

    def create_topk_dropout_strategy(self,
                                     signal: pd.DataFrame,
                                     topk: int = 50,
                                     n_drop: int = 5,
                                     method_sell: str = "bottom",
                                     method_buy: str = "top",
                                     risk_degree: float = 0.95,
                                     only_tradable: bool = True) -> Dict[str, Any]:
        """
        Create TopK Dropout Strategy.

        Selects top-K stocks based on signal, drops bottom N on rebalance.

        Args:
            signal: DataFrame with datetime index and instrument columns containing signals
            topk: Number of stocks to hold
            n_drop: Number of stocks to drop when rebalancing
            method_sell: Method to select stocks to sell ('bottom' or 'worst')
            method_buy: Method to select stocks to buy ('top' or 'best')
            risk_degree: Risk tolerance (0-1, higher = more aggressive)
            only_tradable: Only trade liquid stocks

        Returns:
            Strategy configuration dict
        """
        if not QLIB_AVAILABLE:
            return {"success": False, "error": "Qlib not available"}

        try:
            strategy_config = {
                "class": "TopkDropoutStrategy",
                "module_path": "qlib.contrib.strategy.signal_strategy",
                "kwargs": {
                    "signal": signal,
                    "topk": topk,
                    "n_drop": n_drop,
                    "method_sell": method_sell,
                    "method_buy": method_buy,
                    "risk_degree": risk_degree,
                    "only_tradable": only_tradable
                }
            }

            strategy_id = f"topk_dropout_{topk}_{n_drop}"
            self.strategies[strategy_id] = strategy_config

            return {
                "success": True,
                "strategy_id": strategy_id,
                "strategy_type": "TopK Dropout",
                "config": strategy_config["kwargs"],
                "description": f"Hold top {topk} stocks, drop bottom {n_drop} on rebalance",
                "expected_turnover": f"{(n_drop/topk)*100:.1f}% per rebalance",
                "suitable_for": ["Long-only portfolios", "Stock selection", "Momentum strategies"]
            }
        except Exception as e:
            return {"success": False, "error": f"Failed to create TopK strategy: {str(e)}"}

    def build_topk_dropout_book(self,
                                signal: List[float],
                                assets: Optional[List[str]] = None,
                                topk: int = 50,
                                n_drop: int = 5) -> Dict[str, Any]:
        """
        Rank one cross-section of signal values the way Qlib's TopkDropoutStrategy does.

        TopkDropoutStrategy holds the `topk` best-scored names and, on every rebalance,
        sells the `n_drop` worst-ranked holdings and buys the best-ranked names it does
        not hold. Starting from cash, the first book is the top-k by signal, equally
        weighted; the lowest-ranked `n_drop` of it are the first to go if the ranking
        holds. Pure ranking - no Qlib data is needed.

        Args:
            signal: One score per asset (higher = more attractive)
            assets: Optional names, same order and length as `signal`
            topk: Number of names to hold
            n_drop: Names replaced per rebalance

        Returns:
            Selection, equal weights, drop candidates and the full ranking
        """
        values = [float(v) for v in (signal or [])]
        if not values:
            return {"success": False, "error": "signal is empty"}
        if any(v != v or v in (float('inf'), float('-inf')) for v in values):
            return {"success": False, "error": "signal contains NaN or infinite values"}
        topk = int(topk)
        n_drop = int(n_drop)
        if topk < 1:
            return {"success": False, "error": f"topk must be at least 1 (got {topk})"}
        if n_drop < 0 or n_drop >= topk:
            return {"success": False, "error": f"n_drop must be between 0 and topk - 1 (got {n_drop})"}

        names = [str(a) for a in assets] if assets and len(assets) == len(values) else []
        if not names or len(set(names)) != len(names):
            names = [f"Asset {i + 1}" for i in range(len(values))]

        order = sorted(range(len(values)), key=lambda i: values[i], reverse=True)
        k = min(topk, len(values))
        selected = [names[i] for i in order[:k]]
        weight = 1.0 / k
        weights = {name: weight for name in selected}
        # With no name outside the book there is nothing to rotate into.
        drop_candidates = selected[-n_drop:] if (n_drop > 0 and len(values) > k) else []

        strategy_id = f"topk_dropout_{topk}_{n_drop}"
        self.strategies[strategy_id] = {"topk": topk, "n_drop": n_drop, "selected": selected}

        if drop_candidates:
            rotation = (f"On each rebalance the {n_drop} lowest-ranked holdings are sold and replaced by the "
                        f"best-ranked names not held; first to go if the ranking holds: "
                        f"{', '.join(drop_candidates)}.")
        else:
            rotation = (f"All {len(values)} names are held, so there is nothing to rotate into "
                        f"(give more names than Top-K to see the dropout).")
        return {
            "success": True,
            "strategy_id": strategy_id,
            "strategy_type": "TopK Dropout",
            "selected": selected,
            "next_drop_candidates": drop_candidates,
            "weights": weights,
            "ranking": [{"rank": r + 1, "asset": names[i], "signal": values[i], "held": r < k}
                        for r, i in enumerate(order)],
            "universe_size": len(values),
            "config": {"topk": topk, "n_drop": n_drop, "method_sell": "bottom", "method_buy": "top"},
            "expected_turnover": f"{(n_drop / topk) * 100:.1f}% per rebalance",
            "description": (f"Initial book: top {k} of {len(values)} names by signal, equally weighted "
                            f"({weight * 100:.2f}% each). " + rotation),
            "suitable_for": ["Long-only portfolios", "Stock selection", "Momentum strategies"],
        }

    def create_enhanced_indexing_strategy(self,
                                         signal: pd.DataFrame,
                                         benchmark: str = "SH000300",
                                         tracking_error_target: float = 0.02,
                                         alpha_target: float = 0.01,
                                         active_share_target: float = 0.2) -> Dict[str, Any]:
        """
        Create Enhanced Indexing Strategy.

        Beats benchmark while maintaining low tracking error.

        Args:
            signal: Alpha signal DataFrame
            benchmark: Benchmark index (e.g., 'SH000300' for CSI300)
            tracking_error_target: Target tracking error (e.g., 0.02 = 2%)
            alpha_target: Target excess return (e.g., 0.01 = 1%)
            active_share_target: Target active share (0-1)

        Returns:
            Strategy configuration dict
        """
        if not QLIB_AVAILABLE:
            return {"success": False, "error": "Qlib not available"}

        try:
            strategy_config = {
                "class": "EnhancedIndexingStrategy",
                "module_path": "qlib.contrib.strategy.signal_strategy",
                "kwargs": {
                    "signal": signal,
                    "benchmark": benchmark,
                    "tracking_error": tracking_error_target,
                    "alpha_target": alpha_target,
                    "active_share": active_share_target
                }
            }

            strategy_id = f"enhanced_idx_{benchmark}_{int(tracking_error_target*100)}"
            self.strategies[strategy_id] = strategy_config

            return {
                "success": True,
                "strategy_id": strategy_id,
                "strategy_type": "Enhanced Indexing",
                "config": strategy_config["kwargs"],
                "description": f"Track {benchmark} with TE<{tracking_error_target*100:.1f}%, target alpha {alpha_target*100:.1f}%",
                "expected_tracking_error": f"{tracking_error_target*100:.1f}%",
                "expected_alpha": f"{alpha_target*100:.1f}%",
                "suitable_for": ["Index enhancement", "Low tracking error", "Institutional mandates"]
            }
        except Exception as e:
            return {"success": False, "error": f"Failed to create Enhanced Indexing strategy: {str(e)}"}

    def create_weight_strategy(self,
                               signal: pd.DataFrame,
                               weight_method: str = "signal_proportional",
                               risk_budget: Optional[Dict[str, float]] = None,
                               constraints: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """
        Create Weight-Based Strategy.

        Flexible weight allocation based on signals and constraints.

        Args:
            signal: Signal DataFrame
            weight_method: Method to convert signals to weights
                - 'signal_proportional': Weights proportional to signal strength
                - 'equal_weight': Equal weight all selected stocks
                - 'inverse_volatility': Weight by inverse volatility
                - 'risk_parity': Risk parity weighting
            risk_budget: Dict of sector/factor risk budgets
            constraints: Portfolio constraints (max_weight, min_weight, etc.)

        Returns:
            Strategy configuration dict
        """
        if not QLIB_AVAILABLE:
            return {"success": False, "error": "Qlib not available"}

        try:
            constraints = constraints or {
                "max_stock_weight": 0.05,  # Max 5% per stock
                "min_stock_weight": 0.01,  # Min 1% per stock
                "max_sector_weight": 0.25,  # Max 25% per sector
                "max_turnover": 0.20       # Max 20% turnover
            }

            strategy_config = {
                "class": "WeightStrategyBase",
                "module_path": "qlib.contrib.strategy.signal_strategy",
                "kwargs": {
                    "signal": signal,
                    "weight_method": weight_method,
                    "risk_budget": risk_budget,
                    "constraints": constraints
                }
            }

            strategy_id = f"weight_{weight_method}"
            self.strategies[strategy_id] = strategy_config

            return {
                "success": True,
                "strategy_id": strategy_id,
                "strategy_type": "Weight-Based Strategy",
                "config": strategy_config["kwargs"],
                "description": f"Weight allocation using {weight_method} method",
                "constraints": constraints,
                "suitable_for": ["Custom weighting", "Risk parity", "Flexible allocation"]
            }
        except Exception as e:
            return {"success": False, "error": f"Failed to create Weight strategy: {str(e)}"}

    def create_risk_parity_strategy(self,
                                    returns: pd.DataFrame,
                                    target_risk: float = 0.10,
                                    rebalance_frequency: str = "monthly") -> Dict[str, Any]:
        """
        Create Risk Parity Strategy.

        Allocates capital such that each asset contributes equally to portfolio risk.

        Args:
            returns: Historical returns DataFrame
            target_risk: Target portfolio volatility (e.g., 0.10 = 10% annual)
            rebalance_frequency: How often to rebalance ('daily', 'weekly', 'monthly')

        Returns:
            Strategy configuration and initial weights
        """
        if pd is None or np is None:
            return {"success": False, "error": "Pandas/NumPy not available"}

        try:
            # Calculate covariance matrix
            cov_matrix = returns.cov()

            # Risk parity optimization
            weights = self._calculate_risk_parity_weights(cov_matrix)

            # Scale to target risk. target_risk is an ANNUAL volatility (docstring) but
            # the covariance of periodic returns is per-period: annualise it (daily
            # data, 252 periods) or the scale -- and the leverage -- is ~16x too high.
            portfolio_vol = np.sqrt(weights @ cov_matrix.values @ weights) * np.sqrt(252)
            scale = target_risk / portfolio_vol if portfolio_vol > 0 else 1.0
            scaled_weights = weights * scale

            strategy_id = f"risk_parity_{int(target_risk*100)}"

            return {
                "success": True,
                "strategy_id": strategy_id,
                "strategy_type": "Risk Parity",
                "weights": dict(zip(returns.columns, scaled_weights)),
                "unscaled_weights": dict(zip(returns.columns, weights)),
                "gross_exposure": float(np.sum(scaled_weights)),
                "target_risk": target_risk,
                "rebalance_frequency": rebalance_frequency,
                "description": "Equal risk contribution from each asset",
                "expected_volatility": f"{target_risk*100:.1f}%",
                "risk_contributions": self._calculate_risk_contributions(scaled_weights, cov_matrix),
                "suitable_for": ["Diversified portfolios", "Risk-balanced allocation", "Multi-asset"]
            }
        except Exception as e:
            return {"success": False, "error": f"Failed to create Risk Parity strategy: {str(e)}"}

    def create_mean_variance_strategy(self,
                                      expected_returns: pd.Series,
                                      cov_matrix: pd.DataFrame,
                                      target_return: Optional[float] = None,
                                      risk_free_rate: float = 0.02,
                                      constraints: Optional[Dict] = None) -> Dict[str, Any]:
        """
        Create Mean-Variance Optimization Strategy (Markowitz).

        Args:
            expected_returns: Expected returns for each asset
            cov_matrix: Covariance matrix of returns
            target_return: Target return (if None, maximize Sharpe)
            risk_free_rate: Risk-free rate for Sharpe calculation
            constraints: Portfolio constraints

        Returns:
            Optimal portfolio weights
        """
        if pd is None or np is None:
            return {"success": False, "error": "Pandas/NumPy not available"}

        try:
            n_assets = len(expected_returns)
            constraints_list = constraints or {
                "long_only": True,
                "max_weight": 0.10,  # Max 10% per asset
                "min_weight": 0.0
            }

            # Optimization setup
            def portfolio_stats(weights):
                port_return = np.dot(weights, expected_returns)
                port_vol = np.sqrt(weights @ cov_matrix @ weights)
                sharpe = (port_return - risk_free_rate) / port_vol
                return port_return, port_vol, sharpe

            # Objective: Minimize negative Sharpe ratio
            def neg_sharpe(weights):
                _, _, sharpe = portfolio_stats(weights)
                return -sharpe

            # Constraints
            cons = [{'type': 'eq', 'fun': lambda w: np.sum(w) - 1}]  # Weights sum to 1

            if target_return is not None:
                cons.append({'type': 'eq', 'fun': lambda w: np.dot(w, expected_returns) - target_return})

            # Bounds
            if constraints_list.get("long_only", True):
                bounds = tuple((constraints_list.get("min_weight", 0),
                              constraints_list.get("max_weight", 1)) for _ in range(n_assets))
            else:
                bounds = tuple((-1, 1) for _ in range(n_assets))

            # Initial guess (equal weight)
            init_weights = np.array([1.0/n_assets] * n_assets)

            # Optimize
            result = optimize.minimize(
                neg_sharpe,
                init_weights,
                method='SLSQP',
                bounds=bounds,
                constraints=cons
            )

            if not result.success:
                return {"success": False, "error": "Optimization failed to converge"}

            optimal_weights = result.x
            port_return, port_vol, port_sharpe = portfolio_stats(optimal_weights)

            strategy_id = f"mean_var_{int(port_return*100)}"

            return {
                "success": True,
                "strategy_id": strategy_id,
                "strategy_type": "Mean-Variance Optimization",
                "weights": dict(zip(expected_returns.index, optimal_weights)),
                "expected_return": float(port_return),
                "expected_volatility": float(port_vol),
                "sharpe_ratio": float(port_sharpe),
                "risk_free_rate": risk_free_rate,
                "description": "Markowitz mean-variance optimal portfolio",
                "suitable_for": ["Classical portfolio theory", "Risk-return optimization", "Academic research"]
            }
        except Exception as e:
            return {"success": False, "error": f"Mean-Variance optimization failed: {str(e)}"}

    def _calculate_risk_parity_weights(self, cov_matrix: pd.DataFrame) -> np.ndarray:
        """Calculate risk parity weights using optimization"""
        n_assets = cov_matrix.shape[0]
        cov = np.asarray(cov_matrix, dtype=float)
        vols = np.sqrt(np.clip(np.diag(cov), 1e-18, None))

        # Equal risk contribution via the convex log-barrier problem (Spinu 2013;
        # Maillard, Roncalli & Teiletche 2010):
        #     min_y  0.5 * y' S y - (1/n) * sum(log y),   y > 0
        # Its unique optimum has y_i (S y)_i = 1/n for every i, i.e. equal risk
        # shares; w = y / sum(y). The previous SLSQP least-squares fit on risk
        # shares stalled on non-convex ground: with a hedging (negatively
        # correlated) asset it returned e.g. 50% / 50% / -0.05% risk shares for a
        # 3-asset book and still reported it as risk parity.
        def objective(y):
            return 0.5 * y @ cov @ y - np.sum(np.log(y)) / n_assets

        def gradient(y):
            return cov @ y - 1.0 / (n_assets * y)

        result = optimize.minimize(
            objective,
            1.0 / vols,
            jac=gradient,
            method='L-BFGS-B',
            bounds=[(1e-12, None)] * n_assets,
            options={'ftol': 1e-15, 'gtol': 1e-12, 'maxiter': 10000},
        )
        y = result.x if result.success and np.all(np.isfinite(result.x)) else 1.0 / vols
        # Inverse-volatility is the documented fallback (exact ERC when correlations are equal).
        return y / np.sum(y)

    def _calculate_risk_contributions(self, weights: np.ndarray, cov_matrix: pd.DataFrame) -> Dict[str, float]:
        """Calculate risk contribution of each asset"""
        portfolio_vol = np.sqrt(weights @ cov_matrix @ weights)
        marginal_contrib = cov_matrix @ weights
        risk_contrib = weights * marginal_contrib / portfolio_vol

        return dict(zip(cov_matrix.columns, risk_contrib / risk_contrib.sum()))

    def calculate_portfolio_metrics(self,
                                    returns: pd.Series,
                                    benchmark_returns: Optional[pd.Series] = None,
                                    risk_free_rate: float = 0.02) -> Dict[str, Any]:
        """
        Calculate comprehensive portfolio performance metrics.

        Args:
            returns: Portfolio returns time series
            benchmark_returns: Benchmark returns (optional)
            risk_free_rate: Risk-free rate for Sharpe

        Returns:
            Dict of performance metrics
        """
        if pd is None or np is None:
            return {"success": False, "error": "Pandas/NumPy not available"}

        try:
            # Basic metrics
            total_return = (1 + returns).prod() - 1
            annual_return = (1 + total_return) ** (252 / len(returns)) - 1
            volatility = returns.std() * np.sqrt(252)

            # A ratio whose denominator is zero (returns that do not vary, no loss, no drawdown) is
            # undefined: null, not a 0 that reads as a bad one.
            sharpe = float((annual_return - risk_free_rate) / volatility) if volatility > 1e-12 else None

            # Maximum drawdown
            cumulative = (1 + returns).cumprod()
            # Peak includes the starting capital, so a first-day loss counts.
            running_max = cumulative.expanding().max().clip(lower=1.0)
            drawdown = (cumulative - running_max) / running_max
            max_drawdown = drawdown.min()

            # Sortino ratio: against the deviation below the (daily) risk-free rate.
            from qlib_evaluation import downside_deviation  # here: scipy.stats is slow to load
            downside_std = downside_deviation(returns, risk_free_rate / 252.0)
            sortino = float((annual_return - risk_free_rate) / downside_std) if downside_std > 0 else None

            # Calmar ratio
            calmar = float(annual_return / abs(max_drawdown)) if max_drawdown != 0 else None

            metrics = {
                "success": True,
                "total_return": float(total_return),
                "annual_return": float(annual_return),
                "volatility": float(volatility),
                "n_observations": int(len(returns)),
                "sharpe_ratio": sharpe,
                "sortino_ratio": sortino,
                "calmar_ratio": calmar,
                "max_drawdown": float(max_drawdown),
                "win_rate": float((returns > 0).sum() / len(returns)),
                "best_day": float(returns.max()),
                "worst_day": float(returns.min())
            }

            # Benchmark-relative metrics
            if benchmark_returns is not None:
                excess_returns = returns - benchmark_returns
                tracking_error = excess_returns.std() * np.sqrt(252)
                information_ratio = (float(excess_returns.mean() * 252 / tracking_error)
                                     if tracking_error > 1e-12 else None)

                # Beta and Alpha
                covariance = returns.cov(benchmark_returns)
                benchmark_var = benchmark_returns.var()
                beta = covariance / benchmark_var if benchmark_var > 1e-24 else None
                # Jensen's alpha, both returns arithmetic. The compound annual_return is lower
                # than the arithmetic one by about half the variance: against an arithmetic
                # benchmark that reads as lost skill, even for a copy of the benchmark.
                alpha = None if beta is None else returns.mean() * 252 - (
                    risk_free_rate + beta * (benchmark_returns.mean() * 252 - risk_free_rate))

                metrics.update({
                    "tracking_error": float(tracking_error),
                    "information_ratio": information_ratio,
                    "beta": None if beta is None else float(beta),
                    "alpha": None if alpha is None else float(alpha),
                    "excess_return": float(excess_returns.mean() * 252)
                })

            return metrics

        except Exception as e:
            return {"success": False, "error": f"Metrics calculation failed: {str(e)}"}

    def get_strategy(self, strategy_id: str) -> Dict[str, Any]:
        """Get strategy configuration by ID"""
        if strategy_id not in self.strategies:
            return {"success": False, "error": f"Strategy {strategy_id} not found"}

        return {
            "success": True,
            "strategy_id": strategy_id,
            "config": self.strategies[strategy_id]
        }

    def list_strategies(self) -> Dict[str, Any]:
        """List all created strategies"""
        return {
            "success": True,
            "strategies": list(self.strategies.keys()),
            "count": len(self.strategies)
        }


def _json_safe(obj):
    """Replace NaN / +-Infinity with None before json.dumps.

    Python emits them as bare ``NaN`` / ``Infinity`` tokens, which are not JSON: the
    terminal's parser rejects the WHOLE payload ("malformed JSON") over one empty cell.
    """
    if isinstance(obj, float):
        return obj if obj == obj and obj not in (float('inf'), float('-inf')) else None
    if isinstance(obj, dict):
        return {k: _json_safe(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_json_safe(v) for v in obj]
    return obj


def main():
    """CLI interface for Strategy service"""
    if len(sys.argv) < 2:
        fincept_json.emit({"success": False, "error": "No command specified"})
        sys.exit(1)

    command = sys.argv[1]
    service = StrategyService()

    try:
        params = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}

        if command == "check_status":
            result = {
                "success": True,
                "qlib_available": QLIB_AVAILABLE,
                "pandas_available": pd is not None,
                "numpy_available": np is not None,
                # dir() inside main() lists main's locals, so this was always False
                "scipy_available": 'optimize' in globals() and optimize is not None
            }

        elif command == "create_topk_dropout":
            # The panel sends one cross-section of signal values; rank it into the book
            # (it was discarded and only topk / n_drop were echoed back).
            result = service.build_topk_dropout_book(
                signal=params.get("signal", []),
                assets=params.get("assets"),
                topk=params.get("topk", 50),
                n_drop=params.get("n_drop", 5)
            )

        elif command in ("create_enhanced_indexing", "create_weight_strategy"):
            # These only echoed their inputs back (signal=None, "expected" figures that
            # were the targets typed in). No caller uses them; refuse instead of returning
            # a configuration that looks like a constructed portfolio.
            result = {"success": False,
                      "error": f"{command} is not implemented: it needs a signal panel (datetime x instrument "
                               "scores) and computes no portfolio. Use create_topk_dropout, create_risk_parity "
                               "or create_mean_variance."}

        elif command == "list_strategies":
            result = service.list_strategies()

        elif command == "create_risk_parity":
            rp_returns = pd.DataFrame(params.get("returns", []))
            if rp_returns.shape[0] < 2 or rp_returns.shape[1] < 2:
                raise ValueError("Risk parity needs a returns matrix with at least 2 periods (rows) "
                                 "and 2 assets (columns)")
            names = params.get("assets")
            rp_returns.columns = (list(names) if names and len(names) == rp_returns.shape[1]
                                  else [f"Asset {i + 1}" for i in range(rp_returns.shape[1])])
            result = service.create_risk_parity_strategy(
                returns=rp_returns,
                target_risk=params.get("target_risk", 0.10),
                rebalance_frequency=params.get("rebalance_frequency", "monthly")
            )

        elif command == "create_mean_variance":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            result = service.create_mean_variance_strategy(
                expected_returns=pd.Series(params.get("expected_returns", []), index=assets),
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets),
                target_return=params.get("target_return"),
                risk_free_rate=params.get("risk_free_rate", 0.02),
                constraints=params.get("constraints")
            )

        elif command == "portfolio_metrics":
            result = service.calculate_portfolio_metrics(
                returns=pd.Series(params.get("returns", [])),
                benchmark_returns=pd.Series(params.get("benchmark_returns")) if params.get("benchmark_returns") else None,
                risk_free_rate=params.get("risk_free_rate", 0.02)
            )

        elif command == "get_strategy":
            result = service.get_strategy(params.get("strategy_id", ""))

        else:
            result = {"success": False, "error": f"Unknown command: {command}"}

        fincept_json.emit(_json_safe(result))

    except Exception as e:
        fincept_json.emit({"success": False, "error": str(e)})
        sys.exit(1)


if __name__ == "__main__":
    if sys.argv[2:3] == ["--stdin"]:  # the terminal's way: a Windows command line ends at 32,767 characters
        sys.argv[2] = sys.stdin.read()
    main()
