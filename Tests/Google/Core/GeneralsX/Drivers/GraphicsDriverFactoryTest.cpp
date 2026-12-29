/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <gtest/gtest.h>

#include "GraphicsDriver/GraphicsDriver.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{

class ScopedGraphicsEnvVar
{
public:
	explicit ScopedGraphicsEnvVar(const char *value)
	{
		const char *existing = std::getenv("GENERALSX_GRAPHICS_DRIVER");
		if (existing != nullptr)
		{
			m_hadPrevious = true;
			m_previousValue = existing;
		}
		setEnvValue(value);
	}

	~ScopedGraphicsEnvVar()
	{
		if (m_hadPrevious)
		{
			setEnvValue(m_previousValue.c_str());
		}
		else
		{
			setEnvValue(nullptr);
		}
	}

private:
	static void setEnvValue(const char *value)
	{
#ifdef _WIN32
		_putenv_s("GENERALSX_GRAPHICS_DRIVER", value ? value : "");
#else
		if (value != nullptr)
		{
			setenv("GENERALSX_GRAPHICS_DRIVER", value, 1);
		}
		else
		{
			unsetenv("GENERALSX_GRAPHICS_DRIVER");
		}
#endif
	}

	bool m_hadPrevious = false;
	std::string m_previousValue;
};

class GraphicsDriverFactoryTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		GeneralsX::Graphics::resetGraphicsDriverStateForTesting();
	}

	void TearDown() override
	{
		GeneralsX::Graphics::resetGraphicsDriverStateForTesting();
	}
};

TEST_F(GraphicsDriverFactoryTest, RegisteredDriversSortedByPriorityAndIncludesNull)
{
	const auto &drivers = GeneralsX::Graphics::getRegisteredGraphicsDrivers();
	ASSERT_FALSE(drivers.empty());

	bool foundNull = false;
	for (size_t i = 0; i < drivers.size(); ++i)
	{
		ASSERT_NE(drivers[i], nullptr);
		EXPECT_NE(drivers[i]->requirement, nullptr);
		if (std::strcmp(drivers[i]->id, "null") == 0)
		{
			foundNull = true;
		}
		if (i > 0)
		{
			EXPECT_GE(drivers[i - 1]->defaultPriority, drivers[i]->defaultPriority);
		}
	}
	EXPECT_TRUE(foundNull);
}

TEST_F(GraphicsDriverFactoryTest, AvailableDriversStartsWithAutoAndExcludesNull)
{
	const std::vector<const char *> available = GeneralsX::Graphics::getAvailableGraphicsDrivers();
	ASSERT_FALSE(available.empty());
	EXPECT_STREQ(available.front(), "auto");

	const bool hasNull = std::any_of(available.begin(), available.end(), [](const char *id) {
		return id != nullptr && std::strcmp(id, "null") == 0;
	});
	EXPECT_FALSE(hasNull);

#ifdef SAGE_GFX_DXVK
	const bool hasDxvk = std::any_of(available.begin(), available.end(), [](const char *id) {
		return id != nullptr && std::strcmp(id, "dxvk") == 0;
	});
	EXPECT_TRUE(hasDxvk);
#endif
}

TEST_F(GraphicsDriverFactoryTest, SelectionPrecedenceAndAliases)
{
	ScopedGraphicsEnvVar envGuard(nullptr);

	// Default "auto" picks highest-priority compiled driver.
	const auto *defaultDesc = GeneralsX::Graphics::resolveGraphicsDriver();
	ASSERT_NE(defaultDesc, nullptr);
	EXPECT_STREQ(defaultDesc->id, GeneralsX::Graphics::getRegisteredGraphicsDrivers().front()->id);

	// Configured Options.ini value is honored when higher sources are unset.
	GeneralsX::Graphics::setConfiguredGraphicsDriver("null");
	EXPECT_STREQ(GeneralsX::Graphics::resolveGraphicsDriver()->id, "null");

	// Alias "none" maps to "null".
	GeneralsX::Graphics::setConfiguredGraphicsDriver("none");
	EXPECT_STREQ(GeneralsX::Graphics::resolveGraphicsDriver()->id, "null");

	// Environment variable overrides Options.ini (including setting back to "auto").
	{
		ScopedGraphicsEnvVar autoEnv("auto");
		EXPECT_STREQ(GeneralsX::Graphics::resolveGraphicsDriver()->id, defaultDesc->id);
	}

	// CLI -graphicsDriver overrides env var and Options.ini.
	{
		ScopedGraphicsEnvVar autoEnv("auto");
		GeneralsX::Graphics::setCommandLineGraphicsDriver("null");
		EXPECT_STREQ(GeneralsX::Graphics::resolveGraphicsDriver()->id, "null");
	}

	// Explicit preferredDriver argument overrides CLI.
	EXPECT_STREQ(GeneralsX::Graphics::resolveGraphicsDriver("auto")->id, defaultDesc->id);
}

TEST_F(GraphicsDriverFactoryTest, DisplayNamesForAutoAndKnownDrivers)
{
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("auto"), "Auto (Default)");
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("none"), "Null (Headless)");
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("null"), "Null (Headless)");
#ifdef SAGE_GFX_DXVK
	EXPECT_NE(std::strcmp(GeneralsX::Graphics::getGraphicsDriverDisplayName("dxvk"), "dxvk"), 0);
#endif
}

TEST_F(GraphicsDriverFactoryTest, ProbeAndLastErrorDiagnostics)
{
	char reason[128] = "initial";
	EXPECT_TRUE(GeneralsX::Graphics::probeGraphicsDriver("null", reason, sizeof(reason)));
	EXPECT_STREQ(reason, "");

	EXPECT_FALSE(GeneralsX::Graphics::probeGraphicsDriver("nonexistent", reason, sizeof(reason)));
	EXPECT_NE(reason[0], '\0');

	EXPECT_NE(GeneralsX::Graphics::getLastGraphicsDriverError(), nullptr);
}

TEST_F(GraphicsDriverFactoryTest, GpuTimerHookLifecycle)
{
	int dummyDevice = 0;
	uint64_t seq = 99u;
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameTimeNs(&dummyDevice), 0u);
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameSample(&dummyDevice, &seq), 0u);
	EXPECT_EQ(seq, 0u);

	GeneralsX::Graphics::GpuTimerHook hook;
	hook.deviceToken = &dummyDevice;
	hook.queryLastGpuFrameTimeNs = [](void *) -> uint64_t { return 12345678ull; };
	hook.queryLastGpuFrameSample = [](void *, uint64_t *outSeq) -> uint64_t {
		if (outSeq) *outSeq = 7u;
		return 10000000ull;
	};
	GeneralsX::Graphics::registerGpuTimerHook(hook);

	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameTimeNs(&dummyDevice), 12345678ull);
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameSample(&dummyDevice, &seq), 10000000ull);
	EXPECT_EQ(seq, 7u);
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameTimeNs(nullptr), 0u);

	GeneralsX::Graphics::unregisterGpuTimerHook(&dummyDevice);
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameTimeNs(&dummyDevice), 0u);
	EXPECT_EQ(GeneralsX::Graphics::getLastGpuFrameSample(&dummyDevice, &seq), 0u);
	EXPECT_EQ(seq, 0u);
}

} // namespace
