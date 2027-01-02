/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtest/gtest.h>
#include "Common/GameCommon.h"

// GeneralsX @feature Captain97r 02/01/2027 Run timing checks at both rates in a single test executable.
class SimulationRateTest : public testing::TestWithParam<Int>
{
	void SetUp() override { prepareSimulationRateForGame(GetParam()); }
	void TearDown() override { prepareSimulationRateForGame(DefaultSimulationRate); }
};
