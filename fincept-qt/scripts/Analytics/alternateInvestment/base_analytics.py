"""Alternative Investments Base Analytics Module

Core financial mathematics and abstract base classes for alternative investment analytics.
"""

import numpy as np
import pandas as pd
from decimal import Decimal, getcontext
from typing import List, Optional, Dict, Any, Tuple, Union
from datetime import datetime, timedelta
from abc import ABC, abstractmethod
import logging
import math

from config import (
    MarketData, CashFlow, Performance, AssetParameters, AssetClass,
    Constants, Config, ValidationRules
)

try:
    from market_config import get_market_config, get_market_by_currency, MarketRegion
    MARKET_CONFIG_AVAILABLE = True
except ImportError:
    MARKET_CONFIG_AVAILABLE = False

logger = logging.getLogger(__name__)

# Share of issuers that defaulted within five years, by their rating at the start. Long-run averages over
# good and bad years, not a forecast. The studies have one class for everything from CCC down to C.
CORPORATE_DEFAULT_5Y = {
    'AAA': Decimal('0.0034'), 'AA': Decimal('0.0030'), 'A': Decimal('0.0046'), 'BBB': Decimal('0.0154'),
    'BB': Decimal('0.0643'), 'B': Decimal('0.1735'),
    'CCC': Decimal('0.4858'), 'CC': Decimal('0.4858'), 'C': Decimal('0.4858'),
}
CORPORATE_DEFAULT_SOURCE = ('S&P Global Ratings, 2020 Annual Global Corporate Default And Rating Transition Study, '
                            'average cumulative default rates 1981-2020')
SOVEREIGN_DEFAULT_5Y = {
    'AAA': Decimal('0'), 'AA': Decimal('0'), 'A': Decimal('0.013'), 'BBB': Decimal('0.022'),
    'BB': Decimal('0.041'), 'B': Decimal('0.167'),
    'CCC': Decimal('0.691'), 'CC': Decimal('0.691'), 'C': Decimal('0.691'),
}
SOVEREIGN_DEFAULT_SOURCE = ('S&P Global Ratings, 2020 Annual Sovereign Default And Rating Transition Study, '
                            'foreign-currency average cumulative default rates 1975-2020')

YIELD_CONVENTION = 'One coupon a year, effective annual yield'


class FinancialMath:
    """Core financial mathematics functions following CFA standards"""

    @staticmethod
    def bond_payments(coupon: float, redemption: float, years: float) -> List[Tuple[float, float]]:
        """(years from now, amount) of the payments a bond still makes: one coupon a year, counted back
        from the end, and the redemption together with the last one"""
        count = max(1, math.ceil(years - 1e-9))
        first = years - (count - 1)
        payments = [(first + k, coupon) for k in range(count)]
        payments[-1] = (years, coupon + redemption)
        return payments

    @staticmethod
    def redemption_yield(price, coupon, redemption, years) -> Decimal:
        """
        Effective annual yield of a bond: the rate at which its remaining payments are worth its price.

        Solved, not approximated. The shortcut [C + (F - P) / n] / [(F + P) / 2] is 2 points too low for a
        9 % five-year bond at 60 and 8 points for an 8 % three-year bond at 45.

        Args:
            price: Price per bond, without accrued coupon
            coupon: Amount paid once a year, counted back from the end; 0 for a zero-coupon bond
            redemption: Amount paid with the last coupon
            years: Remaining life. With an odd part of a year the first coupon comes after that part, and the
                buyer pays the coupon accrued since the previous one on top of the price

        Returns:
            Yield as a decimal fraction; negative when less is paid back than the bond costs

        Raises:
            ValueError: when there is no price, no remaining life or nothing to be paid
        """
        p, c, f, t = (float(x) for x in (price, coupon, redemption, years))
        if not all(math.isfinite(x) for x in (p, c, f, t)) or p <= 0 or t <= 0 or c < 0 or f < 0 or c + f <= 0:
            raise ValueError('A yield needs a price above 0, a remaining life and at least one payment')
        payments = FinancialMath.bond_payments(c, f, t)
        paid = p + c * (1.0 - payments[0][0])

        def surplus(rate):  # what the payments are worth less what is paid; falls as the rate rises
            v = 1.0 / (1.0 + rate)
            try:
                return sum(amount * v ** at for at, amount in payments) - paid
            except OverflowError:
                return math.inf

        low, high = -0.99, 1.0
        while surplus(low) < 0 and 1.0 + low > 1e-9:
            low = -1.0 + (1.0 + low) / 10.0
        while surplus(high) > 0 and high < 1e12:
            high *= 2.0
        for _ in range(200):
            mid = 0.5 * (low + high)
            if mid in (low, high):
                break
            if surplus(mid) > 0:
                low = mid
            else:
                high = mid
        return Decimal(repr(0.5 * (low + high)))

    @staticmethod
    def bond_duration(coupon, redemption, years, annual_yield) -> Tuple[Decimal, Decimal]:
        """
        (Macaulay duration in years, convexity) of a bond at an effective annual yield

        Raises:
            ValueError: when there is no remaining life, no payment or the yield is -100 % or less
        """
        c, f, t, y = (float(x) for x in (coupon, redemption, years, annual_yield))
        if not all(math.isfinite(x) for x in (c, f, t, y)) or t <= 0 or y <= -1 or c < 0 or f < 0 or c + f <= 0:
            raise ValueError('A duration needs a remaining life, a yield above -100 % and at least one payment')
        v = 1.0 / (1.0 + y)
        worth = [(at, amount * v ** at) for at, amount in FinancialMath.bond_payments(c, f, t)]
        total = sum(value for _, value in worth)
        macaulay = sum(at * value for at, value in worth) / total
        convexity = sum(at * (at + 1.0) * value for at, value in worth) / total * v * v
        return Decimal(repr(macaulay)), Decimal(repr(convexity))

    @staticmethod
    def irr(cash_flows: List[CashFlow]) -> Optional[Decimal]:
        """
        Internal Rate of Return: the discount rate that makes NPV = 0 (actual/365)

        Solved by private_markets.xirr, which brackets the root. The Newton steps used here before
        left the valid range (rate < -100 %) for a fund that has lost most of its money.

        Args:
            cash_flows: List of CashFlow objects

        Returns:
            IRR as decimal (e.g., 0.15 for 15%), None when no rate fits
        """
        from private_markets import xirr
        rate, _ = xirr([datetime.strptime(cf.date, '%Y-%m-%d') for cf in cash_flows],
                       [float(cf.amount) for cf in cash_flows])
        return None if rate is None else Decimal(str(rate))

    @staticmethod
    def npv(cash_flows: List[CashFlow], discount_rate: Decimal) -> Decimal:
        """
        Calculate Net Present Value
        CFA Standard: NPV = Σ(CF_t / (1+r)^t)

        Args:
            cash_flows: List of CashFlow objects
            discount_rate: Discount rate as decimal

        Returns:
            NPV value
        """
        if not cash_flows:
            return Decimal('0')

        sorted_cfs = sorted(cash_flows, key=lambda x: x.date)
        base_date = datetime.strptime(sorted_cfs[0].date, '%Y-%m-%d')

        npv_value = Decimal('0')
        for cf in sorted_cfs:
            cf_date = datetime.strptime(cf.date, '%Y-%m-%d')
            years = Decimal(str((cf_date - base_date).days)) / Constants.DAYS_IN_YEAR
            present_value = cf.amount / ((Decimal('1') + discount_rate) ** years)
            npv_value += present_value

        return npv_value

    @staticmethod
    def moic(cash_flows: List[CashFlow]) -> Optional[Decimal]:
        """
        Calculate Multiple of Invested Capital
        CFA Standard: MOIC = Total Distributions / Total Contributions

        Args:
            cash_flows: List of CashFlow objects

        Returns:
            MOIC as decimal multiple
        """
        total_invested = Decimal('0')
        total_distributed = Decimal('0')

        for cf in cash_flows:
            if cf.amount < 0:  # Investment/contribution
                total_invested += abs(cf.amount)
            elif cf.amount > 0:  # Distribution
                total_distributed += cf.amount

        if total_invested == 0:
            return None

        return total_distributed / total_invested

    @staticmethod
    def dpi(cash_flows: List[CashFlow]) -> Decimal:
        """
        Calculate Distributions to Paid-In Capital
        CFA Standard: DPI = Cumulative Distributions / Paid-In Capital

        Args:
            cash_flows: List of CashFlow objects

        Returns:
            DPI ratio
        """
        total_paid_in = Decimal('0')
        total_distributions = Decimal('0')

        for cf in cash_flows:
            if cf.cf_type in ['capital_call', 'investment'] or cf.amount < 0:
                total_paid_in += abs(cf.amount)
            elif cf.cf_type == 'distribution' or cf.amount > 0:
                total_distributions += cf.amount

        if total_paid_in == 0:
            return Decimal('0')

        return total_distributions / total_paid_in

    @staticmethod
    def rvpi(cash_flows: List[CashFlow], current_nav: Decimal) -> Decimal:
        """
        Calculate Residual Value to Paid-In Capital
        CFA Standard: RVPI = Net Asset Value / Paid-In Capital

        Args:
            cash_flows: List of CashFlow objects
            current_nav: Current Net Asset Value

        Returns:
            RVPI ratio
        """
        total_paid_in = Decimal('0')

        for cf in cash_flows:
            if cf.cf_type in ['capital_call', 'investment'] or cf.amount < 0:
                total_paid_in += abs(cf.amount)

        if total_paid_in == 0:
            return Decimal('0')

        return current_nav / total_paid_in

    @staticmethod
    def sharpe_ratio(returns: List[Decimal], risk_free_rate: Decimal = None) -> Decimal:
        """
        Calculate Sharpe Ratio
        CFA Standard: (Portfolio Return - Risk-Free Rate) / Portfolio Standard Deviation

        Args:
            returns: List of period returns
            risk_free_rate: Risk-free rate for the period

        Returns:
            Sharpe ratio
        """
        if len(returns) < 2:
            return Decimal('0')

        if risk_free_rate is None:
            risk_free_rate = Config.RISK_FREE_RATE / Constants.MONTHS_IN_YEAR  # Monthly rate

        excess_returns = [r - risk_free_rate for r in returns]
        mean_excess = sum(excess_returns) / len(excess_returns)

        if len(excess_returns) == 1:
            return Decimal('0')

        variance = sum((r - mean_excess) ** 2 for r in excess_returns) / (len(excess_returns) - 1)
        std_dev = variance.sqrt()

        if std_dev == 0:
            return Decimal('0')

        return mean_excess / std_dev

    @staticmethod
    def sortino_ratio(returns: List[Decimal], target_return: Decimal = Decimal('0')) -> Decimal:
        """
        Calculate Sortino Ratio
        CFA Standard: (Portfolio Return - Target Return) / Downside Deviation

        Args:
            returns: List of period returns
            target_return: Target or minimum acceptable return

        Returns:
            Sortino ratio
        """
        if len(returns) < 2:
            return Decimal('0')

        excess_returns = [r - target_return for r in returns]
        mean_excess = sum(excess_returns) / len(excess_returns)

        # Calculate downside deviation (only negative excess returns)
        downside_returns = [r for r in excess_returns if r < 0]

        if not downside_returns:
            return Decimal('999')  # No downside risk

        downside_variance = sum(r ** 2 for r in downside_returns) / len(returns)
        downside_deviation = downside_variance.sqrt()

        if downside_deviation == 0:
            return Decimal('0')

        return mean_excess / downside_deviation

    @staticmethod
    def maximum_drawdown(prices: List[Decimal]) -> Tuple[Decimal, int, int]:
        """
        Calculate Maximum Drawdown
        CFA Standard: Maximum peak-to-trough decline

        Args:
            prices: List of price values

        Returns:
            Tuple of (max_drawdown, peak_index, trough_index)
        """
        if len(prices) < 2:
            return Decimal('0'), 0, 0

        max_dd = Decimal('0')
        peak_idx = 0
        trough_idx = 0
        current_peak = prices[0]
        current_peak_idx = 0

        for i, price in enumerate(prices):
            if price > current_peak:
                current_peak = price
                current_peak_idx = i

            drawdown = (current_peak - price) / current_peak
            if drawdown > max_dd:
                max_dd = drawdown
                peak_idx = current_peak_idx
                trough_idx = i

        return max_dd, peak_idx, trough_idx

    @staticmethod
    def var_historical(returns: List[Decimal], confidence_level: Decimal = Decimal('0.05')) -> Decimal:
        """
        Calculate Historical Value at Risk
        CFA Standard: Historical simulation method

        Args:
            returns: List of historical returns
            confidence_level: Confidence level (e.g., 0.05 for 95% VaR)

        Returns:
            VaR value (positive number representing loss, negative when even the tail is a gain)
        """
        if not returns:
            return Decimal('0')

        sorted_returns = sorted(returns)
        # The 5th worst of 100 at 5 %, not the 6th (as portfolioManagement/math_engine.py)
        index = max(0, math.ceil(round(len(sorted_returns) * float(confidence_level), 9)) - 1)

        return -sorted_returns[min(index, len(sorted_returns) - 1)]

    @staticmethod
    def calmar_ratio(annual_return: Decimal, max_drawdown: Decimal) -> Decimal:
        """
        Calculate Calmar Ratio
        CFA Standard: Annual Return / Maximum Drawdown

        Args:
            annual_return: Annualized return
            max_drawdown: Maximum drawdown

        Returns:
            Calmar ratio
        """
        if max_drawdown == 0:
            return Decimal('999')  # No drawdown

        return annual_return / max_drawdown


class AlternativeInvestmentBase(ABC):
    """
    Abstract base class for all alternative investment types
    Defines common interface and shared functionality
    """

    def __init__(self, parameters: AssetParameters):
        self.parameters = parameters
        self.market_data: List[MarketData] = []
        self.cash_flows: List[CashFlow] = []
        self.performance_history: List[Performance] = []
        self.config = Config()
        self.math = FinancialMath()

        # Load market-specific configuration if available
        self.market_params = None
        if MARKET_CONFIG_AVAILABLE:
            if parameters.market_region:
                try:
                    region = MarketRegion(parameters.market_region)
                    self.market_params = get_market_config(region)
                except ValueError:
                    logger.warning(f"Unknown market region: {parameters.market_region}, using currency fallback")
                    self.market_params = get_market_by_currency(parameters.currency)
            else:
                self.market_params = get_market_by_currency(parameters.currency)

        self._validate_parameters()

    def _validate_parameters(self) -> None:
        """Validate asset parameters"""
        if self.parameters.management_fee:
            if not ValidationRules.validate_management_fee(
                    self.parameters.management_fee,
                    self.parameters.asset_class
            ):
                raise ValueError(f"Invalid management fee: {self.parameters.management_fee}")

        if self.parameters.performance_fee:
            if not ValidationRules.validate_performance_fee(
                    self.parameters.performance_fee,
                    self.parameters.asset_class
            ):
                raise ValueError(f"Invalid performance fee: {self.parameters.performance_fee}")

    def add_market_data(self, data: List[MarketData]) -> None:
        """Add market data to the investment"""
        self.market_data.extend(data)
        self.market_data.sort(key=lambda x: x.timestamp)

    def add_cash_flows(self, cash_flows: List[CashFlow]) -> None:
        """Add cash flows to the investment"""
        self.cash_flows.extend(cash_flows)
        self.cash_flows.sort(key=lambda x: x.date)

    def get_latest_price(self) -> Optional[Decimal]:
        """Get the most recent price"""
        if not self.market_data:
            return None
        return self.market_data[-1].price

    def get_price_history(self, start_date: str = None, end_date: str = None) -> List[MarketData]:
        """Get price history for specified date range"""
        filtered_data = self.market_data

        if start_date:
            filtered_data = [d for d in filtered_data if d.timestamp >= start_date]

        if end_date:
            filtered_data = [d for d in filtered_data if d.timestamp <= end_date]

        return filtered_data

    def calculate_simple_returns(self) -> List[Decimal]:
        """Calculate simple returns from price data"""
        if len(self.market_data) < 2:
            return []

        returns = []
        for i in range(1, len(self.market_data)):
            prev_price = self.market_data[i - 1].price
            curr_price = self.market_data[i].price
            ret = (curr_price - prev_price) / prev_price
            returns.append(ret)

        return returns

    def calculate_log_returns(self) -> List[Decimal]:
        """Calculate logarithmic returns from price data"""
        if len(self.market_data) < 2:
            return []

        returns = []
        for i in range(1, len(self.market_data)):
            prev_price = self.market_data[i - 1].price
            curr_price = self.market_data[i].price
            ret = (curr_price / prev_price).ln()
            returns.append(ret)

        return returns

    def calculate_volatility(self, returns: List[Decimal] = None, annualized: bool = True) -> Decimal:
        """Calculate volatility (standard deviation of returns)"""
        if returns is None:
            returns = self.calculate_simple_returns()

        if len(returns) < 2:
            return Decimal('0')

        mean_return = sum(returns) / len(returns)
        variance = sum((r - mean_return) ** 2 for r in returns) / (len(returns) - 1)
        volatility = variance.sqrt()

        if annualized:
            # Annualize based on frequency (assume daily data)
            volatility *= Constants.BUSINESS_DAYS_IN_YEAR.sqrt()

        return volatility

    def calculate_total_return(self, start_date: str = None, end_date: str = None) -> Decimal:
        """Calculate total return including distributions"""
        price_data = self.get_price_history(start_date, end_date)

        if len(price_data) < 2:
            return Decimal('0')

        # Price appreciation
        start_price = price_data[0].price
        end_price = price_data[-1].price
        price_return = (end_price - start_price) / start_price

        # Add distributions/cash flows
        relevant_cfs = self.cash_flows
        if start_date:
            relevant_cfs = [cf for cf in relevant_cfs if cf.date >= start_date]
        if end_date:
            relevant_cfs = [cf for cf in relevant_cfs if cf.date <= end_date]

        distributions = sum(cf.amount for cf in relevant_cfs if cf.amount > 0)
        distribution_return = distributions / start_price

        return price_return + distribution_return

    def calculate_fees(self, nav: Decimal, period_days: int = 365) -> Dict[str, Decimal]:
        """Calculate management and performance fees"""
        fees = {}

        # Management fee
        if self.parameters.management_fee:
            mgmt_fee = nav * self.parameters.management_fee * (Decimal(str(period_days)) / Constants.DAYS_IN_YEAR)
            fees['management_fee'] = mgmt_fee

        # Performance fee (simplified - would need high water mark tracking)
        if self.parameters.performance_fee:
            # This is a simplified calculation
            returns = self.calculate_simple_returns()
            if returns:
                excess_return = sum(returns) - (self.parameters.hurdle_rate or Decimal('0'))
                if excess_return > 0:
                    perf_fee = nav * excess_return * self.parameters.performance_fee
                    fees['performance_fee'] = perf_fee

        return fees

    @abstractmethod
    def calculate_nav(self) -> Decimal:
        """Calculate Net Asset Value - must be implemented by subclasses"""
        pass

    @abstractmethod
    def calculate_key_metrics(self) -> Dict[str, Any]:
        """Calculate key performance metrics - must be implemented by subclasses"""
        pass

    @abstractmethod
    def valuation_summary(self) -> Dict[str, Any]:
        """Provide valuation summary - must be implemented by subclasses"""
        pass

    def get_performance_summary(self) -> Dict[str, Any]:
        """Get comprehensive performance summary"""
        returns = self.calculate_simple_returns()

        if not returns:
            return {"error": "Insufficient data for performance calculation"}

        volatility = self.calculate_volatility(returns)
        sharpe = self.math.sharpe_ratio(returns)
        sortino = self.math.sortino_ratio(returns)

        prices = [md.price for md in self.market_data]
        max_dd, peak_idx, trough_idx = self.math.maximum_drawdown(prices)

        var_95 = self.math.var_historical(returns, Decimal('0.05'))

        total_return = self.calculate_total_return()

        return {
            'total_return': float(total_return),
            'annualized_return': float(total_return * Constants.DAYS_IN_YEAR / len(self.market_data)),
            'volatility': float(volatility),
            'sharpe_ratio': float(sharpe),
            'sortino_ratio': float(sortino),
            'maximum_drawdown': float(max_dd),
            'var_95': float(var_95),
            'number_of_observations': len(returns),
            'latest_price': float(self.get_latest_price() or 0)
        }


# Export main components
__all__ = ['FinancialMath', 'AlternativeInvestmentBase']