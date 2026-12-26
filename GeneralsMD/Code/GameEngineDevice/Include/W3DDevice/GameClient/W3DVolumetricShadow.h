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

#pragma once

#include "WWMath/matrix4.h"
#include "W3DDevice/GameClient/W3DBufferManager.h"
#include "GameClient/Shadow.h"

///@todo Make the 100 below a 'better' number. Was 32, increased because of overcomplex models.
#define MAX_SHADOW_CASTER_MESHES	160	//number of meshes allowed in animated hierarchy (must be <256 since index is a byte).

class W3DShadowGeometry;	//forward reference
class W3DShadowGeometryManager;	//forward reference
struct Geometry;	//forward reference
struct PolyNeighbor;	//forward reference
class W3DVolumetricShadow;	//forward reference
class Drawable;	//forward reference
class MeshClass;	//forward reference
class W3DShadowGeometryMesh;	//forward reference

struct W3DVolumetricShadowRenderTask : public W3DBufferManager::W3DRenderTask
{
	W3DVolumetricShadow	*m_parentShadow;		///<main casting object to which this volume belongs.
	UnsignedByte		m_meshIndex;		///<mesh index of volume within parent to render.
	UnsignedByte		m_lightIndex;		///<light index of volume within parent to render.
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Cache Pass 1 dynamic VB/IB batch range for Pass 2 reuse.
	Int					m_cachedStartVertex;
	Int					m_cachedStartIndex;
	Int					m_cachedNumVerts;
	Int					m_cachedNumPolys;
	UnsignedInt			m_cachedVbEpoch;
	UnsignedInt			m_cachedIbEpoch;
};

// ShadowManager -------------------------------------------------------------
class W3DVolumetricShadowManager
{

public:

	W3DVolumetricShadowManager();
	~W3DVolumetricShadowManager();
	Bool init();	///<initialize resources used by manager, must have valid D3D device.
	// shadow list management
	void reset();
	W3DVolumetricShadow* addShadow( RenderObjClass *robj, Shadow::ShadowTypeInfo *shadowInfo, Drawable *draw);	///< adds shadow caster to rendering system.
	void removeShadow(W3DVolumetricShadow *shadow);	///< removed shadow from rendering system and frees its resources.
	void removeAllShadows(); ///< Remove all shadows.
	/// queues up a dynamic shadow caster for rendering - only used internally by shadow system.
	void addDynamicShadowTask(W3DVolumetricShadowRenderTask *task)
	{	W3DBufferManager::W3DRenderTask *oldTask=m_dynamicShadowVolumesToRender;
		m_dynamicShadowVolumesToRender=task;
		m_dynamicShadowVolumesToRender->m_nextTask=oldTask;
	}
	void invalidateCachedLightPositions();	///<forces shadow volumes to update regardless of last lightposition
	void loadTerrainShadows();

	// rendering
	void renderShadows( Bool forceStencilFill );
	void ReleaseResources();
	Bool ReAcquireResources();

protected:

		// to render the stencil buffer polygon to the screen
		void renderStencilShadows();

		W3DVolumetricShadow *m_shadowList;
		W3DVolumetricShadowRenderTask *m_dynamicShadowVolumesToRender;
		W3DShadowGeometryManager *m_W3DShadowGeometryManager;
		// GeneralsX @performance Mr. Meeseeks 24/12/2026 Reusable dynamic VB for fullscreen stencil shadow quad (replaces DrawPrimitiveUP).
		IDirect3DVertexBuffer8 *m_stencilQuadVB;
		Int m_stencilQuadX;
		Int m_stencilQuadY;
		Int m_stencilQuadW;
		Int m_stencilQuadH;
		DWORD m_stencilQuadColor;
};

extern W3DVolumetricShadowManager *TheW3DVolumetricShadowManager;

// W3DVolumetricShadow ---------------------------------------------------------------------
class W3DVolumetricShadow	: public Shadow
{
	friend class W3DVolumetricShadowManager;

	enum
	{
		SHADOW_DYNAMIC	=	0x1			//flag indicating a dynamic shadow caster (animated mesh).
	};

	public:

		W3DVolumetricShadow();
		~W3DVolumetricShadow();

	protected:

		virtual void release() override	{TheW3DVolumetricShadowManager->removeShadow(this);}	///<release shadow from manager

		#if defined(RTS_DEBUG)
		virtual void getRenderCost(RenderCost & rc) const override;
		#endif

		// tie in geometry and transformation for this shadow
		void SetGeometry( W3DShadowGeometry *geometry );
		void setShadowLengthScale(Real value) {m_shadowLengthScale = value;}
		void updateOptimalExtrusionPadding();	///<for immobile objects, figure out the length of extrusion needed to hit ground - expensive!
		void setOptimalExtrusionPadding(Real value)	{m_extraExtrusionPadding=value;}
		const W3DShadowGeometry *getGeometry() {return m_geometry;}

		void setRenderObject( RenderObjClass	*robj) {assert(m_robj==nullptr); m_robj=robj;}
 		void setRenderObjExtent ( Real extent) { m_robjExtent = extent; }

		// called once per frame, updates shadow volume when necessary
		void Update();
		void updateVolumes(Real zoffset);	///<update shadow volumes of all meshes in this model
		void updateMeshVolume(Int meshIndex, Int lightIndex, MeshClass *mesh, const Matrix3D *meshXform, const AABoxClass &meshBox, float floorZ);///<update shadow volume of this mesh.

		// GeneralsX @feature Olcay Seygan / Ilyas Akin 08/10/2026 Support volumetric shadows for skinned meshes
		static Bool poseSkinMesh(W3DShadowGeometryMesh *geomMesh, MeshClass *mesh);
		static void releaseSkinScratch(void);	///<free the shared skinning scratch buffers.

		// rendering interface
		void RenderVolume(Int meshIndex, Int lightIndex, W3DVolumetricShadowRenderTask *task = nullptr, Bool reuseDynamicBatch = FALSE);	///<renders a specific volume from the model hierarchy
		// GeneralsX @performance Mr. Meeseeks 26/12/2026 Expose static+dynamic shadow geometry for unified world-space batching
		Bool getBatchedVolumeMeshData(Int meshIndex, Int lightIndex, Geometry *&outGeometry, const Vector3 *&outVerts, Int &outNumVerts, const UnsignedShort *&outIndices, Int &outNumPolys, const Matrix3D *&outWorldXform, Bool &outIsWorldSpace) const;
		///render single mesh which could belong to a larger hierarchy (optimized for static meshes).
		void RenderMeshVolume(Int meshIndex, Int lightIndex, const Matrix3D *meshXform);
		///render single mesh which could belong to a larger hierarchy (optimized for animated meshes).
		void RenderDynamicMeshVolume(Int meshIndex, Int lightIndex, const Matrix3D *meshXform, W3DVolumetricShadowRenderTask *task = nullptr, Bool reuseDynamicBatch = FALSE);
		void RenderMeshVolumeBounds(Int meshIndex, Int lightIndex, const Matrix3D *meshXform);	///<render bounding volume around shadow volume - for debug use.

		void setLightPosHistory(Int lightIndex, Int meshIndex, Vector3 &pos) {m_lightPosHistory[lightIndex][meshIndex]=pos;}	///<updates the last position of light
		W3DVolumetricShadow *m_next;	/// for the shadow manager list

		// silhouette tools
		void buildSilhouette(Int meshIndex, Vector3 *lightPosWorld);
		void addSilhouetteEdge(Int meshIndex, PolyNeighbor *visible, PolyNeighbor *hidden );
		void addNeighborlessEdges(Int meshIndex, PolyNeighbor *us );
		void addSilhouetteIndices(Int meshIndex, Short edgeStart, Short edgeEnd );
		Bool allocateSilhouette(Int meshIndex, Int numVertices, Int numPolygons );  // allocate memory for sil
		void deleteSilhouette(Int meshIndex );  // resets and frees silhouette memory
		void resetSilhouette( Int meshIndex );  // reset silhouette to empty

		// shadow volume access
		void constructVolume( Vector3 *lightPos, Real shadowExtrudeDistance, Int volumeIndex, Int meshIndex );
		void constructVolumeVB( Vector3 *lightPosObject,Real shadowExtrudeDistance, Int volumeIndex, Int meshIndex );
		Bool allocateShadowVolume( Int volumeIndex, Int meshIndex );  // allocate mem
		void deleteShadowVolume( Int volumeIndex );  // delete all volume data
		void resetShadowVolume( Int volumeIndex, Int meshIndex );  // reset shadow volume

		// this is our current geometry we will derive the shadow from
		W3DShadowGeometry *m_geometry;

		RenderObjClass	*m_robj;	///<render object belonging to model casting shadow

		Real	m_shadowLengthScale;	///<scale factor used to reduce/clamp shadow length
 		Real	m_robjExtent;			///<maximum possible horizontal reach of shadow from center of object.
		Real	m_extraExtrusionPadding;	///<amount to extrude shadow beyond where it would normally stop (ground level below object).

		//
		// this geometry is our actual shadow volume data, we have an array
		// of them so we can have separate shadow volume for each light source
		// casting shadows
		//

		static Geometry m_tempShadowVolume;	//scratch buffer to use by all shadows during volume construction.
		Geometry *m_shadowVolume[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];
		W3DBufferManager::W3DVertexBufferSlot *m_shadowVolumeVB[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];
		W3DBufferManager::W3DIndexBufferSlot *m_shadowVolumeIB[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];
		W3DVolumetricShadowRenderTask m_shadowVolumeRenderTask[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];
		Int m_shadowVolumeCount[MAX_SHADOW_CASTER_MESHES];  // how man shadows are valid in m_shadowVolume
		Vector3 m_lightPosHistory[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];
		Matrix4x4 m_objectXformHistory[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];

		// silhouette building space
		Short *m_silhouetteIndex[MAX_SHADOW_CASTER_MESHES];  // silhouette vertex index list, edges occur
									 // as disjoint pairs.  The actual size of this
									 // piece of memory must accommodate #vertices*2
		// GeneralsX @bugfix elmeriniemela 18/10/2026 Int instead of Short: the silhouette of a mesh with more than
		// 5461 polygons or 6553 vertices needs more than 32767 entries.
		Int m_numSilhouetteIndices[MAX_SHADOW_CASTER_MESHES];  // total number of edge indices in the index
									   // array, these are pairs and therefore
									   // always a multiple of two
		Int m_maxSilhouetteEntries[MAX_SHADOW_CASTER_MESHES];  // how big the silhouette index can hold max

		Int	  m_numIndicesPerMesh[MAX_SHADOW_CASTER_MESHES];	///<silhouette indices from each mesh.
		UnsignedInt m_skinRebuiltOnFrame[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];	///<render frame a skinned volume was last rebuilt on
		Vector3 m_skinLastPos[ MAX_SHADOW_LIGHTS ][MAX_SHADOW_CASTER_MESHES];	///<last mesh translation when skinned volume was rebuilt
		// GeneralsX @performance Mr. Meeseeks 26/12/2026 Cache ground height for stationary casters
		Real m_cachedGroundX;
		Real m_cachedGroundY;
		Real m_cachedGroundHeight;
		UnsignedInt m_cachedGroundFrame;
		Bool m_hasCachedGroundHeight;

};
