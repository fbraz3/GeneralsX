/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "Common/GameCommon.h"
#include "WWMath/wwmath.h"

#include <limits>
#include <type_traits>

// GeneralsX @feature Captain97r 05/12/2026 INI templates outlive a match. Keep their authored
// quantities independent of the clock used while the template or a map override was loaded.
template<typename T, int FramePower>
class SimulationValue
{
public:
	SimulationValue() = default;
	explicit SimulationValue(T value) { *this = value; }

	void setFixedValue(T value)
	{
		m_retail = value;
		m_native = value;
	}

	// Assignments expressed in the current world's units, including constructor defaults.
	SimulationValue& operator=(T value)
	{
		if constexpr (std::is_integral<T>::value)
		{
			static_assert(FramePower == 1, "integral simulation values are durations");
			if (value <= 0 || value == (std::numeric_limits<T>::max)())
				setFixedValue(value);
			else if (getSimulationRate() == BaseFps)
			{
				m_retail = value;
				m_native = value > (std::numeric_limits<T>::max)() / 2
					? (std::numeric_limits<T>::max)() : static_cast<T>(value * 2);
			}
			else
			{
				m_native = value;
				m_retail = value / 2 + value % 2;
			}
		}
		else
		{
			constexpr Real scale = FramePower == 1 ? 2.0f : (FramePower == -1 ? 0.5f : 0.25f);
			if (getSimulationRate() == BaseFps)
			{
				m_retail = value;
				m_native = value * scale;
			}
			else
			{
				m_native = value;
				m_retail = value / scale;
			}
		}
		return *this;
	}

	operator T() const { return atRate(getSimulationRate()); }
	T atRate(Int rate) const { return rate == BaseFps ? m_retail : m_native; }

	void setMilliseconds(Real milliseconds)
	{
		static_assert(FramePower == 1, "milliseconds specify a duration");
		m_retail = durationAtRate(milliseconds, BaseFps);
		m_native = durationAtRate(milliseconds, 60);
	}

	void setPerSecond(Real amount, Real unitScale = 1.0f)
	{
		static_assert(FramePower == -1 || FramePower == -2, "expected a rate or acceleration");
		m_retail = perTick(amount, unitScale, BaseFps);
		m_native = perTick(amount, unitScale, 60);
	}

private:
	static T durationAtRate(Real milliseconds, Int rate)
	{
		const Real ticks = milliseconds * (Real(rate) / Real(MSEC_PER_SECOND));
		if constexpr (std::is_integral<T>::value)
			return static_cast<T>(WWMath::Ceilf(ticks));
		else
			return ticks;
	}

	static T perTick(Real amount, Real unitScale, Int rate)
	{
		const Real step = 1.0f / rate;
		return amount * (FramePower == -1 ? step * unitScale : step * step);
	}

	T m_retail;
	T m_native;
};

template<typename T> using SimulationFrameValue = SimulationValue<T, 1>;
template<typename T> using SimulationRateValue = SimulationValue<T, -1>;
template<typename T> using SimulationAccelerationValue = SimulationValue<T, -2>;
