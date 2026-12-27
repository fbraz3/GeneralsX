/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// W3DParticleSys.cpp
// W3D Particle System implementation
// Author: Michael S. Booth, November 2001

#include "GeneralsX/Diagnostics/PerfStats.h"
#include "Common/GlobalData.h"
#include "GameClient/Color.h"
#include "W3DDevice/GameClient/W3DParticleSys.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DSmudge.h"
#include "W3DDevice/GameClient/W3DSnow.h"
#include "W3DDevice/GameClient/W3DTerrainParticles.h"
#include "WW3D2/camera.h"
#include "WW3D2/textureatlas.h"
#include <Utility/algorithm_adapter.h>
#include <cmath>


//------------------------------------------------------------------------------ Performance Timers
//#include "Common/PerfMetrics.h"
//#include "Common/PerfTimer.h"

//-------------------------------------------------------------------------------------------------

static Bool canUseTextureAtlas(const ParticleSystem& system)
{
	return system.isUsingParticles() && system.getParticleAlignment() != ParticleSystemInfo::PARTICLE_ALIGNMENT_CONFORMING;
}

static Bool usesSharedBlendMode(ParticleSystemInfo::ParticleShaderType shaderType, Bool useTextureAtlas)
{
	return useTextureAtlas && (shaderType == ParticleSystemInfo::ALPHA || shaderType == ParticleSystemInfo::ADDITIVE);
}

static ShaderClass getParticleShader(ParticleSystemInfo::ParticleShaderType shaderType, Bool sharedBlend)
{
	if (sharedBlend)
	{
		ShaderClass shader = ShaderClass::_PresetAlphaSpriteShader;
		shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE);
		return shader;
	}

	switch (shaderType)
	{
		case ParticleSystemInfo::ADDITIVE:
			return ShaderClass::_PresetAdditiveSpriteShader;
		case ParticleSystemInfo::ALPHA:
			return ShaderClass::_PresetAlphaSpriteShader;
		case ParticleSystemInfo::ALPHA_TEST:
			return ShaderClass::_PresetATestSpriteShader;
		case ParticleSystemInfo::MULTIPLY:
			return ShaderClass::_PresetMultiplicativeSpriteShader;
		default:
			return ShaderClass();
	}
}

static Vector4 getVertexColor(const RGBColor& color, Real alpha, ParticleSystemInfo::ParticleShaderType shaderType, Bool sharedBlendMode)
{
	if (sharedBlendMode)
	{
		if (shaderType == ParticleSystemInfo::ADDITIVE)
		{
			return Vector4(color.red, color.green, color.blue, 0.0f);
		}
		if (shaderType == ParticleSystemInfo::ALPHA)
		{
			alpha = std::clamp(alpha, 0.0f, 1.0f);
			return Vector4(std::clamp(color.red, 0.0f, 1.0f) * alpha, std::clamp(color.green, 0.0f, 1.0f) * alpha, std::clamp(color.blue, 0.0f, 1.0f) * alpha, alpha);
		}
	}

	return Vector4(color.red, color.green, color.blue, alpha);
}

W3DParticleSystemManager::W3DParticleSystemManager()
{
	m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;

	m_pointGroup = nullptr;
	m_streakLine = nullptr;
	m_terrainParticles = nullptr;
	m_posBuffer = nullptr;
	m_RGBABuffer = nullptr;
	m_sizeBuffer = nullptr;
	m_angleBuffer = nullptr;
	m_readyToRender = false;

	m_onScreenParticleCount = 0;

	m_pointGroup = NEW PointGroupClass();
	//m_streakLine = nullptr;
	m_streakLine = NEW StreakLineClass();
	m_terrainParticles = NEW W3DTerrainParticles();
	m_textureAtlas = NEW TextureAtlasClass();

	m_posBuffer = NEW_REF( ShareBufferClass<Vector3>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_posBuffer") );
	m_RGBABuffer = NEW_REF( ShareBufferClass<Vector4>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_RGBABuffer") );
	m_sizeBuffer = NEW_REF( ShareBufferClass<float>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_sizeBuffer") );
	m_angleBuffer = NEW_REF( ShareBufferClass<uint8>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_angleBuffer") );
}

W3DParticleSystemManager::~W3DParticleSystemManager()
{
	delete m_pointGroup;

//	W3DDisplay::m_3DScene->Remove_Render_Object( m_streakLine );

	if (m_streakLine)
	{
		REF_PTR_RELEASE(m_streakLine);
	}

	delete m_terrainParticles;
	m_terrainParticles = nullptr;
	m_particleTextureCache.clear();
	delete m_textureAtlas;
	m_textureAtlas = nullptr;

	REF_PTR_RELEASE(m_posBuffer);
	REF_PTR_RELEASE(m_RGBABuffer);
	REF_PTR_RELEASE(m_sizeBuffer);
	REF_PTR_RELEASE(m_angleBuffer);
}

// GeneralsX @bugfix fbraz 26/11/2026 Release cached particle textures during reset before W3DDisplay/DX8Wrapper shuts down.
void W3DParticleSystemManager::reset()
{
	ParticleSystemManager::reset();
	m_particleTextureCache.clear();
	if (m_textureAtlas)
	{
		m_textureAtlas->Reset();
	}
	m_batchTexture.Clear();
	if (m_pointGroup)
	{
		m_pointGroup->Set_Texture(nullptr);
	}
	if (m_streakLine)
	{
		m_streakLine->Set_Texture(nullptr);
	}
	if (m_terrainParticles)
	{
		m_terrainParticles->setTexture(nullptr);
	}
}

/**
 * Hack because DoParticles is called from Flush(), which is called
 * multiple times per frame.  We only want to render once.
 * @todo Clean up the flag/Flush hack.
 */
void W3DParticleSystemManager::queueParticleRender()
{
	m_readyToRender = true;
}

/**
 * Nasty hack to render particles last. Called directly by WW3D::Flush()
 */
void DoParticles( RenderInfoClass &rinfo )
{
	if (TheParticleSystemManager)
		TheParticleSystemManager->doParticles(rinfo);
}

void W3DParticleSystemManager::doParticles(RenderInfoClass &rinfo)
{

	if (m_readyToRender == false)
		return;

	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6 particle render timer
	GeneralsX::Diagnostics::PerfStats::ScopedNsTimer perfTimer(&GeneralsX::Diagnostics::PerfStats::addParticlesNs);

	// external mechanism must tell us when it's OK to render again...
	m_readyToRender = false;

	//reset each frame
	/// @todo lorenzen sez: this should be debug only:
	m_onScreenParticleCount = 0;

 	const FrustumClass & frustum = rinfo.Camera.Get_Frustum();
	AABoxClass bbox;

	//Get a bounding box around our visible universe.  Bounded by terrain and the sky
	//so much tighter fitting volume than what's actually visible.  This will cull
	//particles falling under the ground.

 	TheTerrainRenderObject->getMaximumVisibleBox(frustum, &bbox, TRUE);
	m_currentBoundingBox = bbox;

	//@todo lorenzen sez: put these in registers for sure
	Real bcX = bbox.Center.X;
	Real bcY = bbox.Center.Y;
	Real bcZ = bbox.Center.Z;
	Real beX = bbox.Extent.X;
	Real beY = bbox.Extent.Y;
	Real beZ = bbox.Extent.Z;

	unsigned int personalities[MAX_POINTS_PER_GROUP];


	m_fieldParticleCount = 0;

	const Bool drawSmudge = TheSmudgeManager && TheSmudgeManager->getHardwareSupport() && TheGlobalData->m_useHeatEffects;

	if (drawSmudge)
	{
		TheSmudgeManager->resetDraw();
	}

	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Run deferred atlas eviction once per frame before any cache-hit lookup.
	if (m_textureAtlas)
	{
		m_textureAtlas->Process_Pending_Eviction();
	}

	// Number of particles/points being rendered.
	UnsignedInt pointCount = 0;

	ParticleSystemManager::ParticleSystemList &particleSysList = TheParticleSystemManager->getAllParticleSystems();
	for( ParticleSystemManager::ParticleSystemListIt it = particleSysList.begin(); it != particleSysList.end(); ++it)
	{
		ParticleSystem *sys = (*it);
		if (!sys) {
			continue;
		}

		// only look at particle/point style systems
		if (sys->isUsingDrawables())
			continue;

		Particle *firstParticle = sys->getFirstParticle();
		if (!firstParticle)
			continue;

		// Handle smudge type particles (preserve explicit isCulled flags for TheSmudgeManager).
		if (sys->isUsingSmudge())
		{
			if (!drawSmudge)
				continue;

			UnsignedInt smudgeCount = 0;
			for (Particle *p = firstParticle; p; p = p->m_systemNext)
			{
				const Coord3D *pos = p->getPosition();
				const Real psize = p->getSize();
				if (std::fabs(pos->x - bcX) > (beX + psize) ||
					std::fabs(pos->y - bcY) > (beY + psize) ||
					std::fabs(pos->z - bcZ) > (beZ + psize))
				{
					p->setIsCulled(true);
					continue;
				}
				p->setIsCulled(false);
				smudgeCount++;
				if (Smudge *smudge = TheSmudgeManager->findSmudge(p))
				{
					smudge->m_draw = true;
				}
			}
			(void)smudgeCount;
			continue;
		}

		// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 fuse visibility culling & emission into a single pass.
		// Check first visible particle lazily before touching texture/atlas caches.
		Particle *firstVisible = nullptr;
		for (Particle *vp = firstParticle; vp; vp = vp->m_systemNext)
		{
			const Coord3D *pos = vp->getPosition();
			const Real psize = vp->getSize();
			if (std::fabs(pos->x - bcX) <= (beX + psize) &&
				std::fabs(pos->y - bcY) <= (beY + psize) &&
				std::fabs(pos->z - bcZ) <= (beZ + psize))
			{
				firstVisible = vp;
				break;
			}
		}
		if (!firstVisible)
			continue;

		// TheSuperHackers @performance Ronin/Mauller 09/08/2026 Implement batched rendering for similar particles.
		// GeneralsX @performance Mr. Meeseeks 26/12/2026 Cache resolved TextureClass* AND atlas location keyed by atlas generation.
		RefCountPtr<TextureClass> texture;
		CachedParticleTexture *cachedEntry = nullptr;
		const ParticleSystemTemplate *sysTemplate = sys->getTemplate();
		const AsciiString &texName = sys->getParticleTypeName();
		if (sysTemplate != nullptr)
		{
			auto cacheIt = m_particleTextureCache.find(sysTemplate);
			if (cacheIt != m_particleTextureCache.end() && cacheIt->second.name == texName)
			{
				cachedEntry = &cacheIt->second;
				texture = cachedEntry->texture;
			}
			else
			{
				texture.Assign_No_Add_Ref(W3DDisplay::m_assetManager->Get_Texture(texName.str()));
				CachedParticleTexture &entry = m_particleTextureCache[sysTemplate];
				entry.name = texName;
				entry.texture = texture;
				entry.atlasGeneration = 0u;
				entry.atlasLocation = TextureAtlasClass::TextureLocation::Create_Invalid();
				cachedEntry = &entry;
			}
		}
		else
		{
			texture.Assign_No_Add_Ref(W3DDisplay::m_assetManager->Get_Texture(texName.str()));
		}

		// TheSuperHackers @performance stephanmeesters 21/11/2026 Find or insert the texture into a common texture atlas.
		const ParticleSystemInfo::ParticleShaderType shaderType = sys->getShaderType();
		RectClass uvRect(0.0f, 0.0f, 1.0f, 1.0f);
		Bool useTextureAtlas = FALSE;
		if (canUseTextureAtlas(*sys) && texture.Peek() != nullptr)
		{
			const Bool premultiply = (shaderType == ParticleSystemInfo::ALPHA);
			const uint32_t atlasGen = m_textureAtlas->Get_Generation();
			if (cachedEntry != nullptr &&
				cachedEntry->atlasLocation.page != nullptr &&
				cachedEntry->atlasGeneration == atlasGen &&
				cachedEntry->atlasPremultiply == premultiply)
			{
				texture = cachedEntry->atlasLocation.page;
				uvRect = cachedEntry->atlasLocation.uvRect;
				useTextureAtlas = TRUE;
			}
			else
			{
				const TextureAtlasClass::TextureLocation location = m_textureAtlas->Find_Or_Insert(*texture.Peek(), premultiply);
				if (cachedEntry != nullptr)
				{
					cachedEntry->atlasGeneration = m_textureAtlas->Get_Generation();
					cachedEntry->atlasPremultiply = premultiply;
					cachedEntry->atlasLocation = location;
				}
				if (location.page != nullptr)
				{
					texture = location.page;
					uvRect = location.uvRect;
					useTextureAtlas = TRUE;
				}
			}
		}

		const Bool useSharedBlendMode = usesSharedBlendMode(shaderType, useTextureAtlas);
		const ShaderClass shader = getParticleShader(shaderType, useSharedBlendMode);

		const Bool canBatch = sys->isUsingParticles();
		const Bool batchDone = finishedBatch(*sys, texture, shader);
		if (!canBatch || batchDone)
		{
			flushParticleBatch(rinfo, pointCount);
		}

		// setup a new particle batch texture if prior batch was flushed.
		if (canBatch && m_batchTexture == nullptr)
		{
			initializeBatch(*sys, texture, shader);
		}

		UnsignedInt startCount = pointCount;

		// build W3D particle buffer
		Vector3 *posArray = m_posBuffer->Get_Array();
		Real *sizeArray = m_sizeBuffer->Get_Array();
		Vector4 *RGBAArray = m_RGBABuffer->Get_Array();
		uint8 *angleArray = m_angleBuffer->Get_Array();
		const UnsignedInt groupLimit = sys->isUsingStreak() ? static_cast<UnsignedInt>(MAX_STREAK_POINTS) : static_cast<UnsignedInt>(MAX_POINTS_PER_GROUP);
		const Bool isFieldSys = (sys->getPriority() == AREA_EFFECT && sys->isFieldParticle());

		// Emit visible particles starting from firstVisible (already proven in view).
		for (Particle *p = firstVisible; p; p = p->m_systemNext)
		{
			const Coord3D *pos = p->getPosition();
			const Real psize = p->getSize();
			if (p != firstVisible &&
				(std::fabsf(pos->x - bcX) > (beX + psize) ||
				 std::fabsf(pos->y - bcY) > (beY + psize) ||
				 std::fabsf(pos->z - bcZ) > (beZ + psize)))
			{
				continue;
			}

			m_fieldParticleCount += isFieldSys;

			personalities[pointCount] = p->getPersonality();

			posArray[pointCount].X = pos->x;
			posArray[pointCount].Y = pos->y;
			posArray[pointCount].Z = pos->z;

			sizeArray[pointCount] = psize;

			RGBAArray[pointCount] = getVertexColor(*p->getColor(), p->getAlpha(), shaderType, useSharedBlendMode);

			m_uvRects[pointCount] = uvRect;
			angleArray[pointCount] = (uint8)(p->getAngle() * 255.0f / (2.0f * PI));

			if (++pointCount == groupLimit)
			{
				if (!canBatch)
				{
					break;
				}

				m_onScreenParticleCount += (pointCount - startCount);
				flushParticleBatch(rinfo, pointCount);
				initializeBatch(*sys, texture, shader);
				startCount = 0;
			}
		}

		if (pointCount == startCount)
		{
			continue;	//this system has no particles to render
		}

		const UnsignedInt volumeParticleDepth = sys->getVolumeParticleDepth();

		// Handle drawing streak type particles.
		if ( sys->isUsingStreak() && (pointCount >= 2) )
		{
			m_streakLine->Reset_Line();

			m_streakLine->Set_Texture( texture.Peek() );
			m_streakLine->Set_Shader(shader);

			//UPDATE THE STREAK'S ARRAYS
			m_streakLine->Set_LocsWidthsColors(
				pointCount,
				m_posBuffer->Get_Array(),
				m_sizeBuffer->Get_Array(),
				m_RGBABuffer->Get_Array(),
				&personalities[0]
				);

			//WWASSERT( m_streakLine->Get_Num_Points() == pointCount );

			// This is the happy place for this!
			RGBAArray[0].X = 0;//eliminates the scissor edge on the trailing edge of the streak
			RGBAArray[0].Y = 0;
			RGBAArray[0].Z = 0;
			RGBAArray[0].W = 0;


			//RENDER STREAK!
			m_streakLine->Render( rinfo );
			m_onScreenParticleCount += (pointCount - startCount);
			pointCount = startCount;
		}
		// Handle lone streak type particles by drawing them as regular particles.
		else if (sys->isUsingStreak() && (pointCount == 1))
		{
			m_onScreenParticleCount += (pointCount - startCount);
			initializeBatch(*sys, texture, shader);
			flushParticleBatch(rinfo, pointCount);
			startCount = 0;
		}
		// Handle volumetric type particle systems.
		else if( sys->isUsingVolumeParticles() && volumeParticleDepth > DEFAULT_VOLUME_PARTICLE_DEPTH )
		{
			m_pointGroup->Set_Texture( texture.Peek() );
			m_pointGroup->Set_Flag( PointGroupClass::TRANSFORM, true );	// transform to screen space
			m_pointGroup->Set_Shader(shader);

			/// @todo Use both QUADS and TRIS for particles
			m_pointGroup->Set_Point_Mode( PointGroupClass::QUADS );
			m_pointGroup->Set_Arrays( m_posBuffer, m_RGBABuffer, nullptr, m_sizeBuffer, m_angleBuffer, nullptr, pointCount );
			m_pointGroup->Set_Billboard(sys->getParticleAlignment() == ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD);

			/// @todo Support animated texture particles
			/// @todo lorenzen sez: unimplemented code wastes cpu cycles
			m_pointGroup->Set_Point_Frame( 0 );

			m_pointGroup->RenderVolumeParticle( rinfo, volumeParticleDepth);
			m_onScreenParticleCount += (pointCount - startCount);
			pointCount = startCount;
		}


		/// @todo lorenzen sez: this should be debug only:
		//add particle count to total
		m_onScreenParticleCount += (pointCount - startCount);

	/*
		// draw the wind vector for this particle system on the screen
		UnsignedInt width = TheDisplay->getWidth();
		UnsignedInt height = TheDisplay->getHeight();
		Coord3D worldStart, worldEnd;
		ICoord2D pixelStart, pixelEnd;
		sys->getPosition( &worldStart );
		worldEnd.x = Cos( sys->getWindAngle() ) * 50.0f + worldStart.x;
		worldEnd.y = Sin( sys->getWindAngle() ) * 50.0f + worldStart.y;
		worldEnd.z = worldStart.z;
		TheTacticalView->worldToScreen( &worldStart, &pixelStart );
		TheTacticalView->worldToScreen( &worldEnd, &pixelEnd );
		Color colorStart = GameMakeColor( 255, 255, 255, 255 );
		Color colorEnd = GameMakeColor( 255, 128, 128, 255 );
		TheDisplay->drawLine( pixelStart.x, pixelStart.y, pixelEnd.x, pixelEnd.y, 1.0f, colorStart, colorEnd );
	*/


	}

	// TheSuperHackers @info Flush the last batch if one is pending.
	flushParticleBatch(rinfo, pointCount);

		/// @todo lorenzen sez: this should be debug only:
	TheParticleSystemManager->setOnScreenParticleCount(m_onScreenParticleCount);

	//Draw any particles belonging to weather effects
	if (TheSnowManager)
		((W3DSnowManager *)TheSnowManager)->render(rinfo);

	//Now process screen smudges which are particles that distort the background behind them.
	if(TheSmudgeManager)
	{
		((W3DSmudgeManager *)TheSmudgeManager)->render(rinfo);
	}
}

Bool W3DParticleSystemManager::finishedBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture, const ShaderClass& shader)
{
	return texture.Peek() != m_batchTexture.Peek() ||
		shader.Get_Bits() != m_batchShader.Get_Bits() ||
		system.getParticleAlignment() != m_batchParticleAlignment;
}

void W3DParticleSystemManager::initializeBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture, const ShaderClass& shader)
{
	m_batchTexture = texture;
	m_batchShader = shader;
	m_batchParticleAlignment = system.getParticleAlignment();
}

void W3DParticleSystemManager::flushParticleBatch(RenderInfoClass& rinfo, UnsignedInt& pointCount)
{
	if (pointCount > 0)
	{
		if (m_batchParticleAlignment == ParticleSystemInfo::PARTICLE_ALIGNMENT_CONFORMING)
		{
			m_terrainParticles->setTexture(m_batchTexture.Peek());
			m_terrainParticles->setShader( m_batchShader );
			m_terrainParticles->setArrays( m_posBuffer, m_RGBABuffer, m_sizeBuffer, m_angleBuffer, pointCount );
			m_terrainParticles->setBoundingBox( m_currentBoundingBox );
			m_terrainParticles->render();
		}
		else // draw regular point group
		{
			m_pointGroup->Set_Texture(m_batchTexture.Peek());
			m_pointGroup->Set_Shader(m_batchShader);
			m_pointGroup->Set_Flag(PointGroupClass::TRANSFORM, true);
			m_pointGroup->Set_Point_Mode(PointGroupClass::QUADS);
			m_pointGroup->Set_Arrays(m_posBuffer, m_RGBABuffer, nullptr, m_sizeBuffer, m_angleBuffer, nullptr, pointCount);
			m_pointGroup->Set_Billboard(m_batchParticleAlignment == ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD);
			m_pointGroup->Set_Point_Frame(0);
			m_pointGroup->Set_Texture_UV_Rects(m_uvRects);
			m_pointGroup->Render(rinfo);
		}

		pointCount = 0;
	}

	m_batchTexture.Clear();
	m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;
	m_batchShader = ShaderClass();
}
