#pragma once
namespace fincept::trading {

/// Register every broker's instrument list with SymbolResolver. Repeating it does nothing.
void register_instrument_sources();

} // namespace fincept::trading
