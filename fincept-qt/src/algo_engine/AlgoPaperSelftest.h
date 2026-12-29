// src/algo_engine/AlgoPaperSelftest.h
#pragma once

namespace fincept::algo {

/// Headless self-test of paper deployments in a paper account: the real engine and runner on
/// prices of a made-up symbol, in a portfolio of its own that is deleted afterwards. Checks the
/// size of an entry, that its fills, cash and fees are those of the account, that an order the
/// account cannot pay for is refused, that a position closed by hand is gone for the deployment
/// too, two deployments on opposite sides of one symbol, and STOP with a position open.
/// Returns 0 on pass, 1 on any failure. Run with: --selftest-algo-paper.
int run_algo_paper_selftest();

} // namespace fincept::algo
