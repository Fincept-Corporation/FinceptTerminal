#pragma once
// WorkflowPaperBook — the paper account the PAPER orders of workflows are booked in.
//
// It belongs to no broker and to no screen, so no broker stream and no open window feeds it.
// It lives on the delayed public prices, like the built-in paper account:
// trading::PaperMarkService marks its positions and fills its resting orders, and a node that
// needs a price now asks here. Symbols are stored as the nodes spell them ("RELIANCE" on NSE),
// so the exchange of each one is remembered to find its public price. Main thread only.

#include "trading/PaperTrading.h"

#include <QString>

#include <functional>

namespace fincept::workflow::paper_book {

/// The book's portfolio id. Created on first use, with cash in the user's display currency;
/// from then on its positions are marked and its resting orders are matched.
QString portfolio_id();

/// At launch: go on marking and matching a book that still holds positions or resting orders.
/// Creates nothing.
void resume();

/// Yahoo ticker of a symbol traded on `exchange`; empty when it has no public price (NFO, MCX
/// and CDS contracts) or the exchange is not known: a bare name would be read as a US listing.
QString price_symbol(const QString& symbol, const QString& exchange);

/// The exchange a stored symbol was last traded on; empty when no order names one.
QString exchange_of(const QString& stored_symbol);

/// Currency the prices of a stored symbol are quoted in; empty when not known.
QString currency_of(const QString& stored_symbol);

/// Whether the book gets prices for a stored symbol. Without them a position keeps the price it
/// was opened at, which says nothing about its value now.
bool is_priced(const QString& stored_symbol);

/// Before an order of the book is placed (`closing`: it reduces a position): the exchange rate its
/// cash is booked at. False with `why` when it is needed and not known yet; never booked 1:1.
bool prepare_fx(const QString& symbol, const QString& exchange, bool closing, QString* why);

/// An order for `symbol` was just booked: its price is followed at once, not at the next pass.
void placed(const QString& symbol, const QString& exchange);

/// The newest public price of a symbol, fetched unless a current one is held. `quote` is
/// invalid when there is none, and `why` says why. May answer before it returns.
using PriceCallback = std::function<void(const trading::PtDelayedQuote& quote, const QString& why)>;
void fetch_price(const QString& symbol, const QString& exchange, PriceCallback cb);

} // namespace fincept::workflow::paper_book
