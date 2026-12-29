"""
AI Quant Lab - Portfolio Optimization Module
Advanced portfolio optimization algorithms including:
- Mean-Variance Optimization (Markowitz)
- Black-Litterman Model
- Risk Parity
- Hierarchical Risk Parity (HRP)
- Minimum Variance Portfolio
- Maximum Sharpe Portfolio
- Maximum Diversification
"""

import json
import sys
import os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import fincept_json
from typing import Dict, List, Any, Optional, Union, Tuple
import warnings
warnings.filterwarnings('ignore')

try:
    import pandas as pd
    import numpy as np
    from scipy import optimize
    from scipy.cluster.hierarchy import linkage, dendrogram
    from scipy.spatial.distance import squareform
    SCIPY_AVAILABLE = True
except ImportError:
    SCIPY_AVAILABLE = False
    pd = None
    np = None
    optimize = None


class PortfolioOptimizationService:
    """
    Advanced portfolio optimization service.

    Implements state-of-the-art portfolio construction methods.
    """

    def __init__(self):
        self.portfolios = {}

    def black_litterman(self,
                       market_caps: pd.Series,
                       cov_matrix: pd.DataFrame,
                       views: Dict[str, float],
                       view_confidences: Dict[str, float],
                       risk_free_rate: float = 0.02,
                       tau: float = 0.025,
                       risk_aversion: float = 2.5) -> Dict[str, Any]:
        """
        Black-Litterman portfolio optimization.

        Combines market equilibrium with investor views.

        Args:
            market_caps: Market capitalizations (proxy for equilibrium weights)
            cov_matrix: Covariance matrix of returns
            views: Dict of asset -> expected total return
            view_confidences: Dict of asset -> confidence, 0 (ignore the view) to 1
                (certain): the share of the way from the equilibrium estimate to the
                view that the view moves it on its own
            risk_free_rate: Risk-free rate
            tau: Scaling factor for uncertainty in prior (typically 0.01-0.05)
            risk_aversion: Market risk aversion coefficient

        Returns:
            Optimal portfolio weights and expected returns
        """
        if not SCIPY_AVAILABLE:
            return {"success": False, "error": "SciPy not available"}

        try:
            # Step 1: Calculate market equilibrium returns (reverse optimization).
            # delta * Sigma * w is the return ABOVE the risk-free rate; the views are total
            # returns, so the rate is added before the two are blended.
            market_weights = market_caps / market_caps.sum()
            equilibrium_returns = risk_free_rate + risk_aversion * cov_matrix @ market_weights

            # Step 2: Prepare views
            assets = list(cov_matrix.columns)
            n_assets = len(assets)
            tau_cov = tau * cov_matrix.values

            # A view on asset i with uncertainty omega moves its estimate by the share
            #     tau*s_ii / (tau*s_ii + omega)
            # of the way from the equilibrium to the view. That share is the confidence c, so
            #     omega = tau*s_ii * (1 - c) / c
            # c = 0: omega is infinite, the view says nothing and is left out. c = 1: omega is
            # zero, the estimate is the view.
            active = []
            for asset, view_return in views.items():
                if asset not in assets:
                    raise ValueError(f"the view on {asset} is not about one of the assets")
                confidence = float(view_confidences[asset]) if asset in view_confidences else float("nan")
                if not 0.0 <= confidence <= 1.0:
                    raise ValueError(f"the view on {asset} needs a confidence between 0 and 1")
                if confidence > 0:
                    active.append((assets.index(asset), float(view_return), confidence))

            P = np.zeros((len(active), n_assets))  # one row per view
            Q = np.zeros(len(active))              # view returns
            omega = np.zeros(len(active))
            for i, (idx, view_return, confidence) in enumerate(active):
                P[i, idx] = 1.0
                Q[i] = view_return
                omega[i] = tau_cov[idx, idx] * (1 - confidence) / confidence

            # Step 3: Black-Litterman formula, in the form that inverts the view block only
            # (a certain view has omega = 0, which has no inverse)
            prior = equilibrium_returns.values
            gain = tau_cov @ P.T @ np.linalg.inv(P @ tau_cov @ P.T + np.diag(omega))
            posterior_returns = prior + gain @ (Q - P @ prior)
            M = tau_cov - gain @ P @ tau_cov  # uncertainty left in the estimate

            # Posterior covariance
            posterior_cov = cov_matrix + M

            # Step 4: Optimize portfolio with posterior estimates
            # Maximize utility: w'μ - (λ/2)w'Σw
            def neg_utility(weights):
                return -(weights @ posterior_returns - (risk_aversion/2) * weights @ posterior_cov @ weights)

            constraints = [{'type': 'eq', 'fun': lambda w: np.sum(w) - 1}]
            bounds = tuple((0, 1) for _ in range(n_assets))
            init_weights = market_weights.values

            result = optimize.minimize(
                neg_utility,
                init_weights,
                method='SLSQP',
                bounds=bounds,
                constraints=constraints
            )

            if not result.success:
                return {"success": False, "error": "Optimization failed"}

            optimal_weights = result.x

            # Calculate portfolio statistics
            port_return = optimal_weights @ posterior_returns
            port_vol = np.sqrt(optimal_weights @ posterior_cov @ optimal_weights)
            sharpe = (port_return - risk_free_rate) / port_vol

            return {
                "success": True,
                "method": "Black-Litterman",
                "weights": dict(zip(assets, optimal_weights)),
                "expected_return": float(port_return),
                "expected_volatility": float(port_vol),
                "sharpe_ratio": float(sharpe),
                "equilibrium_returns": dict(zip(assets, equilibrium_returns)),
                "posterior_returns": dict(zip(assets, posterior_returns)),
                "risk_free_rate": float(risk_free_rate),
                "views_incorporated": len(active),
                "market_weights": {asset: float(market_weights[asset]) for asset in assets},
                "views": {assets[idx]: view_return for idx, view_return, _ in active},
                "description": "Black-Litterman combines market equilibrium with investor views"
            }

        except Exception as e:
            return {"success": False, "error": f"Black-Litterman failed: {str(e)}"}

    def hierarchical_risk_parity(self,
                                 cov_matrix: pd.DataFrame) -> Dict[str, Any]:
        """
        Hierarchical Risk Parity (HRP) portfolio.

        Tree-based allocation using machine learning clustering.
        More stable than traditional optimization.

        Args:
            cov_matrix: Covariance matrix of returns

        Returns:
            HRP portfolio weights
        """
        if not SCIPY_AVAILABLE:
            return {"success": False, "error": "SciPy not available"}

        try:
            # Step 1: Tree clustering on the correlation IMPLIED by the covariance
            # (corr_ij = cov_ij / (sd_i * sd_j)). This used cov_matrix.corr(), which
            # treats the covariance matrix's columns as data series and correlates
            # THEM -- a different matrix -- so the clustering (and the weights) were
            # built on the wrong distances.
            sd = np.sqrt(np.clip(np.diag(cov_matrix.values), 1e-18, None))
            corr_matrix = pd.DataFrame(np.clip(cov_matrix.values / np.outer(sd, sd), -1.0, 1.0),
                                       index=cov_matrix.index, columns=cov_matrix.columns)
            np.fill_diagonal(corr_matrix.values, 1.0)
            dist_matrix = np.sqrt((1 - corr_matrix) / 2)  # Distance metric
            link = linkage(squareform(dist_matrix.values), method='single')

            # Step 2: Quasi-diagonalization (reorder assets)
            sorted_indices = self._get_quasi_diag(link)
            sorted_assets = cov_matrix.columns[sorted_indices].tolist()

            # Step 3: Recursive bisection
            weights = pd.Series(1.0, index=sorted_assets)
            cluster_items = [sorted_assets]

            while len(cluster_items) > 0:
                cluster_items = [
                    item[j:k]
                    for item in cluster_items
                    for j, k in ((0, len(item)//2), (len(item)//2, len(item)))
                    if len(item) > 1
                ]

                for i in range(0, len(cluster_items), 2):
                    cluster_0 = cluster_items[i]
                    cluster_1 = cluster_items[i+1] if i+1 < len(cluster_items) else cluster_0

                    # Calculate cluster variances
                    cov_0 = cov_matrix.loc[cluster_0, cluster_0]
                    cov_1 = cov_matrix.loc[cluster_1, cluster_1]

                    ivp_0 = 1.0 / np.diag(cov_0)  # Inverse variance portfolio
                    ivp_1 = 1.0 / np.diag(cov_1)

                    ivp_0 /= ivp_0.sum()
                    ivp_1 /= ivp_1.sum()

                    var_0 = ivp_0 @ cov_0 @ ivp_0
                    var_1 = ivp_1 @ cov_1 @ ivp_1

                    # Allocate by inverse variance
                    alpha = 1 - var_0 / (var_0 + var_1)

                    weights[cluster_0] *= alpha
                    weights[cluster_1] *= (1 - alpha)

            # Normalize, and put the weights back in the covariance's asset order:
            # they were built in the clustered (quasi-diagonal) order, and the
            # volatility below multiplied that vector against the UN-reordered
            # covariance -- pairing each weight with another asset's variance.
            weights /= weights.sum()
            weights = weights.reindex(cov_matrix.columns)

            # Calculate portfolio stats
            port_vol = np.sqrt(weights.values @ cov_matrix.values @ weights.values)

            return {
                "success": True,
                "method": "Hierarchical Risk Parity",
                "weights": weights.to_dict(),
                "expected_volatility": float(port_vol),
                "num_assets": len(weights),
                "description": "HRP uses machine learning clustering for robust allocation",
                "advantages": [
                    "No matrix inversion (numerically stable)",
                    "Handles multicollinearity well",
                    "Out-of-sample robustness"
                ]
            }

        except Exception as e:
            return {"success": False, "error": f"HRP failed: {str(e)}"}

    def minimum_variance_portfolio(self,
                                   cov_matrix: pd.DataFrame,
                                   constraints: Optional[Dict] = None) -> Dict[str, Any]:
        """
        Minimum Variance Portfolio.

        Minimizes portfolio volatility regardless of returns.

        Args:
            cov_matrix: Covariance matrix
            constraints: Optional constraints (max_weight, etc.)

        Returns:
            Minimum variance portfolio
        """
        if not SCIPY_AVAILABLE:
            return {"success": False, "error": "SciPy not available"}

        try:
            n_assets = cov_matrix.shape[0]
            constraints_dict = constraints or {}

            # Objective: minimize variance
            def portfolio_variance(weights):
                return weights @ cov_matrix @ weights

            # Constraints
            cons = [{'type': 'eq', 'fun': lambda w: np.sum(w) - 1}]

            # Bounds
            max_weight = constraints_dict.get("max_weight", 1.0)
            min_weight = constraints_dict.get("min_weight", 0.0)
            bounds = tuple((min_weight, max_weight) for _ in range(n_assets))

            # Initial guess
            init_weights = np.array([1.0/n_assets] * n_assets)

            # Optimize
            result = optimize.minimize(
                portfolio_variance,
                init_weights,
                method='SLSQP',
                bounds=bounds,
                constraints=cons
            )

            if not result.success:
                return {"success": False, "error": "Optimization failed"}

            optimal_weights = result.x
            port_vol = np.sqrt(portfolio_variance(optimal_weights))

            return {
                "success": True,
                "method": "Minimum Variance",
                "weights": dict(zip(cov_matrix.columns, optimal_weights)),
                "expected_volatility": float(port_vol),
                "description": "Minimum risk portfolio, ignores expected returns",
                "suitable_for": ["Risk-averse investors", "Low volatility mandates"]
            }

        except Exception as e:
            return {"success": False, "error": f"Minimum variance failed: {str(e)}"}

    def maximum_sharpe_portfolio(self,
                                 expected_returns: pd.Series,
                                 cov_matrix: pd.DataFrame,
                                 risk_free_rate: float = 0.02,
                                 constraints: Optional[Dict] = None) -> Dict[str, Any]:
        """
        Maximum Sharpe Ratio Portfolio.

        Finds the tangency portfolio on the efficient frontier.

        Args:
            expected_returns: Expected returns vector
            cov_matrix: Covariance matrix
            risk_free_rate: Risk-free rate
            constraints: Optional constraints

        Returns:
            Maximum Sharpe portfolio
        """
        if not SCIPY_AVAILABLE:
            return {"success": False, "error": "SciPy not available"}

        try:
            n_assets = len(expected_returns)
            constraints_dict = constraints or {}

            # Objective: maximize Sharpe ratio
            def neg_sharpe(weights):
                port_return = weights @ expected_returns
                port_vol = np.sqrt(weights @ cov_matrix @ weights)
                return -(port_return - risk_free_rate) / port_vol

            # Constraints
            cons = [{'type': 'eq', 'fun': lambda w: np.sum(w) - 1}]

            # Bounds
            max_weight = constraints_dict.get("max_weight", 1.0)
            min_weight = constraints_dict.get("min_weight", 0.0)
            bounds = tuple((min_weight, max_weight) for _ in range(n_assets))

            # Initial guess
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
                return {"success": False, "error": "Optimization failed"}

            optimal_weights = result.x
            port_return = optimal_weights @ expected_returns
            port_vol = np.sqrt(optimal_weights @ cov_matrix @ optimal_weights)
            sharpe = (port_return - risk_free_rate) / port_vol

            return {
                "success": True,
                "method": "Maximum Sharpe Ratio",
                "weights": dict(zip(expected_returns.index, optimal_weights)),
                "expected_return": float(port_return),
                "expected_volatility": float(port_vol),
                "sharpe_ratio": float(sharpe),
                "risk_free_rate": risk_free_rate,
                "description": "Tangency portfolio with highest risk-adjusted returns",
                "suitable_for": ["Performance maximization", "Unconstrained mandates"]
            }

        except Exception as e:
            return {"success": False, "error": f"Maximum Sharpe failed: {str(e)}"}

    def efficient_frontier(self,
                          expected_returns: pd.Series,
                          cov_matrix: pd.DataFrame,
                          num_portfolios: int = 100,
                          risk_free_rate: float = 0.02) -> Dict[str, Any]:
        """
        Calculate the efficient frontier.

        Args:
            expected_returns: Expected returns
            cov_matrix: Covariance matrix
            num_portfolios: Number of portfolios to generate
            risk_free_rate: Risk-free rate used for each frontier point's Sharpe ratio

        Returns:
            Efficient frontier portfolios
        """
        if not SCIPY_AVAILABLE:
            return {"success": False, "error": "SciPy not available"}

        try:
            n_assets = len(expected_returns)

            # Find min and max return portfolios
            min_var_port = self.minimum_variance_portfolio(cov_matrix)
            if not min_var_port["success"]:
                return min_var_port

            min_return = min(expected_returns)
            max_return = max(expected_returns)

            # Generate portfolios along frontier
            target_returns = np.linspace(min_return, max_return, num_portfolios)
            frontier_portfolios = []

            for target_ret in target_returns:
                # Optimize for minimum variance given target return
                def portfolio_variance(weights):
                    return weights @ cov_matrix @ weights

                cons = [
                    {'type': 'eq', 'fun': lambda w: np.sum(w) - 1},
                    {'type': 'eq', 'fun': lambda w: w @ expected_returns - target_ret}
                ]

                bounds = tuple((0, 1) for _ in range(n_assets))
                init_weights = np.array([1.0/n_assets] * n_assets)

                result = optimize.minimize(
                    portfolio_variance,
                    init_weights,
                    method='SLSQP',
                    bounds=bounds,
                    constraints=cons
                )

                if result.success:
                    weights = result.x
                    vol = np.sqrt(portfolio_variance(weights))
                    frontier_portfolios.append({
                        "return": float(target_ret),
                        "volatility": float(vol),
                        "sharpe": float((target_ret - risk_free_rate) / vol),
                        "weights": dict(zip(expected_returns.index, weights))
                    })

            return {
                "success": True,
                "frontier": frontier_portfolios,
                "num_portfolios": len(frontier_portfolios),
                "description": "Efficient frontier: risk-return trade-off curve"
            }

        except Exception as e:
            return {"success": False, "error": f"Efficient frontier failed: {str(e)}"}

    def _get_quasi_diag(self, link):
        """Get quasi-diagonal order from linkage"""
        link = link.astype(int)
        sorted_items = pd.Series([link[-1, 0], link[-1, 1]])
        num_items = link[-1, 3]

        while sorted_items.max() >= num_items:
            sorted_items.index = range(0, sorted_items.shape[0] * 2, 2)
            df = sorted_items[sorted_items >= num_items]
            i = df.index
            j = df.values - num_items
            sorted_items[i] = link[j, 0]
            df = pd.Series(link[j, 1], index=i+1)
            sorted_items = pd.concat([sorted_items, df])  # Series.append was removed in pandas 2
            sorted_items = sorted_items.sort_index()
            sorted_items.index = range(sorted_items.shape[0])

        return sorted_items.tolist()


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
    """CLI interface"""
    if len(sys.argv) < 2:
        fincept_json.emit({"success": False, "error": "No command specified"})
        sys.exit(1)

    command = sys.argv[1]
    service = PortfolioOptimizationService()

    try:
        params = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}

        if command == "check_status":
            result = {
                "success": True,
                "scipy_available": SCIPY_AVAILABLE,
                "methods_available": [
                    "black_litterman", "hierarchical_risk_parity",
                    "minimum_variance", "maximum_sharpe", "efficient_frontier"
                ]
            }

        elif command == "black_litterman":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            # The panel sends views / confidences as flat lists, one entry per asset in
            # the order the assets were typed. The model wants {asset: value} dicts --
            # passing the raw arrays failed with "'numpy.ndarray' object has no
            # attribute 'items'" on every run.
            def as_asset_map(value, field):
                if isinstance(value, dict):
                    return {str(k): float(v) for k, v in value.items()}
                values = [float(v) for v in (value or [])]
                if len(values) > len(assets):
                    raise ValueError(f"{field} has {len(values)} entries but only {len(assets)} assets were given")
                return dict(zip(assets, values))

            views_map = as_asset_map(params.get("views"), "views")
            conf_map = as_asset_map(params.get("view_confidences"), "view_confidences")
            if len(conf_map) != len(views_map):
                raise ValueError("Each view needs exactly one confidence "
                                 f"(got {len(views_map)} view(s) and {len(conf_map)} confidence(s))")
            result = service.black_litterman(
                market_caps=pd.Series(params.get("market_caps", []), index=assets),
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets),
                views=views_map,
                view_confidences=conf_map,
                risk_free_rate=params.get("risk_free_rate", 0.02),
                tau=params.get("tau", 0.025),
                risk_aversion=params.get("risk_aversion", 2.5)
            )

        elif command == "hierarchical_risk_parity":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            result = service.hierarchical_risk_parity(
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets)
            )

        elif command == "minimum_variance":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            result = service.minimum_variance_portfolio(
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets),
                constraints=params.get("constraints")
            )

        elif command == "maximum_sharpe":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            result = service.maximum_sharpe_portfolio(
                expected_returns=pd.Series(params.get("expected_returns", []), index=assets),
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets),
                risk_free_rate=params.get("risk_free_rate", 0.02),
                constraints=params.get("constraints")
            )

        elif command == "efficient_frontier":
            cov_raw = params.get("cov_matrix", [])
            assets = params.get("assets", [f"A{i}" for i in range(len(cov_raw))])
            result = service.efficient_frontier(
                expected_returns=pd.Series(params.get("expected_returns", []), index=assets),
                cov_matrix=pd.DataFrame(cov_raw, index=assets, columns=assets),
                num_portfolios=params.get("num_portfolios", 100),
                risk_free_rate=float(params.get("risk_free_rate", 0.02))
            )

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
