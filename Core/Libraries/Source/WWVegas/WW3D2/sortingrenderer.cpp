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

/***********************************************************************************************
 ***              C O N F I D E N T I A L  ---  W E S T W O O D  S T U D I O S               ***
 ***********************************************************************************************
 *                                                                                             *
 *                 Project Name : ww3d                                                         *
 *                                                                                             *
 *                     $Archive:: /Commando/Code/ww3d2/sortingrenderer.cpp                    $*
 *                                                                                             *
 *              Original Author:: Greg Hjelstrom                                               *
 *                                                                                             *
 *                       Author : Kenny Mitchell                                               *
 *                                                                                             *
 *                     $Modtime:: 06/27/02 1:27p                                              $*
 *                                                                                             *
 *                    $Revision:: 2                                                           $*
 *                                                                                             *
 * 06/26/02 KM Matrix name change to avoid MAX conflicts                                       *
 * 06/27/02 KM Changes to max texture stage caps																*
 * - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

#include "sortingrenderer.h"
#include "GeneralsX/Diagnostics/PerfStats.h"
#include "dx8vertexbuffer.h"
#include "dx8indexbuffer.h"
#include "dx8wrapper.h"
#include "Renderer.h"
#include "vertmaterial.h"
#include "texture.h"
#include "d3d8.h"
#include "statistics.h"
#include "GraphicsDriver/GraphicsDriver.h"
#include <WWDebug/wwprofile.h>
#include <Utility/cmath_adapter.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <list>
#include <vector>


bool SortingRendererClass::_EnableTriangleDraw=true;
static unsigned DEFAULT_SORTING_POLY_COUNT = 16384;	// (count * 3) must be less than 65536
static unsigned DEFAULT_SORTING_VERTEX_COUNT = 32768;	// count must be less than 65536

void SortingRendererClass::SetMinVertexBufferSize( unsigned val )
{
	DEFAULT_SORTING_VERTEX_COUNT = val;
	DEFAULT_SORTING_POLY_COUNT = val/2;	//typically have 2:1 vertex:triangle ratio.
}

struct ShortVectorIStruct
{
	unsigned short i;
	unsigned short j;
	unsigned short k;
};

struct TempIndexStruct
{
	ShortVectorIStruct tri;
	unsigned short idx;
	float z;
};

// ----------------------------------------------------------------------------
struct SortEntry
{
	uint32_t sortKey;
	uint32_t itemIndex;
	uint16_t nodeId;
	uint16_t kind; // 0 = triangle, 1 = billboard
};

static inline uint32_t Float_To_Sortable_U32(float z)
{
	uint32_t bits = 0u;
	std::memcpy(&bits, &z, sizeof(bits));
	const uint32_t mask = (bits & 0x80000000u) ? 0xFFFFFFFFu : 0x80000000u;
	return bits ^ mask;
}

static void Radix_Sort_Entries(std::vector<SortEntry> &entries, std::vector<SortEntry> &scratch)
{
	const size_t n = entries.size();
	if (n <= 1u)
	{
		return;
	}
	if (n <= 64u)
	{
		for (size_t i = 1u; i < n; ++i)
		{
			const SortEntry val = entries[i];
			size_t j = i;
			while (j > 0u && entries[j - 1u].sortKey > val.sortKey)
			{
				entries[j] = entries[j - 1u];
				--j;
			}
			entries[j] = val;
		}
		return;
	}

	uint32_t hist[4][256] = {};
	for (size_t i = 0u; i < n; ++i)
	{
		const uint32_t k = entries[i].sortKey;
		++hist[0][k & 0xFFu];
		++hist[1][(k >> 8u) & 0xFFu];
		++hist[2][(k >> 16u) & 0xFFu];
		++hist[3][(k >> 24u) & 0xFFu];
	}

	scratch.resize(n);
	std::vector<SortEntry> *src = &entries;
	std::vector<SortEntry> *dst = &scratch;
	bool swapped = false;

	for (unsigned pass = 0u; pass < 4u; ++pass)
	{
		const unsigned shift = pass * 8u;
		uint32_t *counts = hist[pass];
		bool skipPass = false;
		uint32_t sum = 0u;
		uint32_t offsets[256];
		for (unsigned b = 0u; b < 256u; ++b)
		{
			if (counts[b] == n)
			{
				skipPass = true;
				break;
			}
			offsets[b] = sum;
			sum += counts[b];
		}
		if (skipPass)
		{
			continue;
		}
		const SortEntry *sdata = src->data();
		SortEntry *ddata = dst->data();
		for (size_t i = 0u; i < n; ++i)
		{
			const uint32_t bucket = (sdata[i].sortKey >> shift) & 0xFFu;
			ddata[offsets[bucket]++] = sdata[i];
		}
		std::swap(src, dst);
		swapped = !swapped;
	}

	if (swapped)
	{
		entries.swap(scratch);
	}
}

// ----------------------------------------------------------------------------

class SortingNodeStruct
{
	W3DMPO_CODE(SortingNodeStruct)

public:
	RenderStateStruct sorting_state;

	Vector3 transformed_center;
	unsigned short start_index;			// First index used in the ib
	unsigned short polygon_count;			// Polygon count to process (3 indices = one polygon)
	unsigned short min_vertex_index;		// First index used in the vb
	unsigned short vertex_count;			// Number of vertices used in vb
	bool is_billboard = false;
	unsigned billboard_offset = 0u;
	unsigned billboard_count = 0u;
};

typedef std::list<SortingNodeStruct*> SortingNodeStructList;
static SortingNodeStructList sorted_list;
static SortingNodeStructList unsorted_list;
static SortingNodeStructList clean_list;
static unsigned total_sorting_vertices;
static std::vector<GeneralsX::Graphics::BillboardInstance> sorting_billboard_pool;
static std::vector<GeneralsX::Graphics::BillboardInstance> sorted_billboard_scratch;
static std::vector<SortEntry> sort_entries;
static std::vector<SortEntry> sort_entries_scratch;
static std::vector<ShortVectorIStruct> sorted_tri_indices;
static std::vector<uint32_t> tri_entry_slots;

static SortingNodeStruct* Get_Sorting_Struct()
{
	if (!clean_list.empty()) {
		SortingNodeStruct* state = clean_list.front();
		clean_list.pop_front();
		return state;
	}
	return W3DNEW SortingNodeStruct();
}

// ----------------------------------------------------------------------------
//
// Temporary arrays for the sorting system
//
// ----------------------------------------------------------------------------

static TempIndexStruct* temp_index_array;
static unsigned temp_index_array_count;

static TempIndexStruct* Get_Temp_Index_Array(unsigned count)
{
	if (count < DEFAULT_SORTING_POLY_COUNT)
		count = DEFAULT_SORTING_POLY_COUNT;
	if (count>temp_index_array_count) {
		delete[] temp_index_array;
		temp_index_array=W3DNEWARRAY TempIndexStruct[count];
		temp_index_array_count=count;
	}
	return temp_index_array;
}

// ----------------------------------------------------------------------------
//
// Insert triangles to the sorting system.
//
// ----------------------------------------------------------------------------

void SortingRendererClass::Insert_Triangles(
	const SphereClass& bounding_sphere,
	unsigned short start_index,
	unsigned short polygon_count,
	unsigned short min_vertex_index,
	unsigned short vertex_count)
{
	if (!WW3D::Is_Sorting_Enabled()) {
		Renderer::Draw_Triangles(start_index,polygon_count,min_vertex_index,vertex_count);
		return;
	}

	SNAPSHOT_SAY(("SortingRenderer::Insert(start_i: %d, polygons : %d, min_vi: %d, vertex_count: %d)",
		start_index,polygon_count,min_vertex_index,vertex_count));


	DX8_RECORD_SORTING_RENDER(polygon_count,vertex_count);

	SortingNodeStruct* state=Get_Sorting_Struct();

	DX8Wrapper::Get_Render_State(state->sorting_state);

 	WWASSERT(
		((state->sorting_state.index_buffer_type==BUFFER_TYPE_SORTING || state->sorting_state.index_buffer_type==BUFFER_TYPE_DYNAMIC_SORTING) &&
		(state->sorting_state.vertex_buffer_types[0]==BUFFER_TYPE_SORTING || state->sorting_state.vertex_buffer_types[0]==BUFFER_TYPE_DYNAMIC_SORTING)));


	state->start_index=start_index;
	state->polygon_count=polygon_count;
	state->min_vertex_index=min_vertex_index;
	state->vertex_count=vertex_count;
	state->is_billboard=false;
	state->billboard_offset=0u;
	state->billboard_count=0u;

	if (bounding_sphere.Is_Valid())
	{
		// GeneralsX @bugfix Mr. Meeseeks 15/11/2026 RenderStateStruct stores world/view as transposed Matrix4x4
		const Matrix4x4 mtx=state->sorting_state.view.Transpose()*state->sorting_state.world.Transpose();
		Matrix4x4::Transform_Vector(mtx,bounding_sphere.Center,&state->transformed_center);

		Insert_To_Sorted_List(state);
	}
	else
	{
		// TheSuperHackers @perf stephanmeesters 04/07/2026 Nodes without bounding information do not require sorting.
		state->transformed_center = Vector3(0.0f, 0.0f, 0.0f);
		unsorted_list.push_back(state);
	}

#ifdef DEBUG_CRASHING
	SortingVertexBufferClass* vertex_buffer=static_cast<SortingVertexBufferClass*>(state->sorting_state.vertex_buffers[0]);
	WWASSERT(vertex_buffer);
	WWASSERT(state->vertex_count<=vertex_buffer->Get_Vertex_Count());

	unsigned short* indices=nullptr;
	SortingIndexBufferClass* index_buffer=static_cast<SortingIndexBufferClass*>(state->sorting_state.index_buffer);
	WWASSERT(index_buffer);
	indices=index_buffer->index_buffer;
	WWASSERT(indices);
	indices+=state->start_index;
	indices+=state->sorting_state.iba_offset;

	for (int i=0;i<state->polygon_count;++i) {
		unsigned short idx1=indices[i*3]-state->min_vertex_index;
		unsigned short idx2=indices[i*3+1]-state->min_vertex_index;
		unsigned short idx3=indices[i*3+2]-state->min_vertex_index;
		WWASSERT(idx1<state->vertex_count);
		WWASSERT(idx2<state->vertex_count);
		WWASSERT(idx3<state->vertex_count);
	}
#endif // DEBUG_CRASHING
}

// ----------------------------------------------------------------------------
//
// Insert triangles to the sorting system, with no bounding information.
//
// ----------------------------------------------------------------------------

void SortingRendererClass::Insert_Triangles(
	unsigned short start_index,
	unsigned short polygon_count,
	unsigned short min_vertex_index,
	unsigned short vertex_count)
{
	Insert_Triangles(SphereClass(),start_index,polygon_count,min_vertex_index,vertex_count);
}

void SortingRendererClass::Insert_Billboards(
	const GeneralsX::Graphics::BillboardInstance *billboards,
	unsigned count)
{
	if (!billboards || count == 0u)
	{
		return;
	}
	if (!WW3D::Is_Sorting_Enabled())
	{
		const unsigned int submitted = DX8Wrapper::Draw_Billboards_Instanced(billboards, count);
		if (submitted < count)
		{
			DX8Wrapper::Draw_Billboards_Fallback(billboards + submitted, count - submitted);
		}
		return;
	}

	DX8_RECORD_SORTING_RENDER(count * 2u, count * 4u);

	SortingNodeStruct *state = Get_Sorting_Struct();
	DX8Wrapper::Get_Render_State(state->sorting_state);
	for (int i = 0; i < MAX_VERTEX_STREAMS; ++i)
	{
		REF_PTR_RELEASE(state->sorting_state.vertex_buffers[i]);
	}
	REF_PTR_RELEASE(state->sorting_state.index_buffer);
	state->start_index = 0u;
	state->polygon_count = 0u;
	state->min_vertex_index = 0u;
	state->vertex_count = 0u;
	state->transformed_center = Vector3(0.0f, 0.0f, 0.0f);
	state->is_billboard = true;
	state->billboard_offset = static_cast<unsigned>(sorting_billboard_pool.size());
	state->billboard_count = count;
	sorting_billboard_pool.insert(sorting_billboard_pool.end(), billboards, billboards + count);
	unsorted_list.push_back(state);
}

// ----------------------------------------------------------------------------
//
// Flush all sorting polygons.
//
// ----------------------------------------------------------------------------

void Release_Refs(SortingNodeStruct* state)
{
	int i;
	for (i=0;i<MAX_VERTEX_STREAMS;++i) {
		REF_PTR_RELEASE(state->sorting_state.vertex_buffers[i]);
	}
	REF_PTR_RELEASE(state->sorting_state.index_buffer);
	REF_PTR_RELEASE(state->sorting_state.material);
	for (i=0;i<Renderer::Get_Max_Textures_Per_Pass();++i)
	{
		REF_PTR_RELEASE(state->sorting_state.Textures[i]);
	}
}

static unsigned overlapping_node_count;
static unsigned overlapping_polygon_count;
static unsigned overlapping_vertex_count;
static unsigned overlapping_billboard_count;
static const unsigned MAX_OVERLAPPING_NODES=4096;
static SortingNodeStruct* overlapping_nodes[MAX_OVERLAPPING_NODES];

// ----------------------------------------------------------------------------

void SortingRendererClass::Insert_To_Sorted_List(SortingNodeStruct *state)
{
	/// @todo lorenzen sez use a bucket sort here... and stop copying so much data so many times

	for (SortingNodeStructList::iterator node = sorted_list.begin(); node != sorted_list.end(); ++node)
	{
		if (state->transformed_center.Z > (*node)->transformed_center.Z) {
			sorted_list.insert(node, state);
			return;
		}
	}

	sorted_list.push_back(state);
}

// ----------------------------------------------------------------------------

void SortingRendererClass::Insert_To_Sorting_Pool(SortingNodeStruct* state)
{
	if (overlapping_node_count>=MAX_OVERLAPPING_NODES) {
		Release_Refs(state);
		delete state;
		WWASSERT(0);
		return;
	}

	overlapping_nodes[overlapping_node_count]=state;
	if (state->is_billboard)
	{
		overlapping_billboard_count += state->billboard_count;
	}
	else
	{
		overlapping_vertex_count+=state->vertex_count;
		overlapping_polygon_count+=state->polygon_count;
	}
	overlapping_node_count++;
}

// ----------------------------------------------------------------------------
//static unsigned prevLight = 0xffffffff;

static bool Same_Render_State(const RenderStateStruct& a, const RenderStateStruct& b)
{
	if (a.shader.Get_Bits() != b.shader.Get_Bits() || a.material != b.material)
	{
		return false;
	}

	for (int i = 0; i < Renderer::Get_Max_Textures_Per_Pass(); ++i)
	{
		if (a.Textures[i] != b.Textures[i])
		{
			return false;
		}
	}

	if (memcmp(&a.world, &b.world, sizeof(a.world)) != 0 ||
	    memcmp(&a.view, &b.view, sizeof(a.view)) != 0)
	{
		return false;
	}

	if (a.material->Get_Lighting() &&
	    (memcmp(a.LightEnable, b.LightEnable, sizeof(a.LightEnable)) != 0 ||
	     memcmp(a.Lights, b.Lights, sizeof(a.Lights)) != 0))
	{
		return false;
	}

	return true;
}

static void Apply_Render_State(RenderStateStruct& render_state)
{
	Renderer::Set_Shader(render_state.shader);

	Renderer::Set_Material(render_state.material);

	for (int i=0;i<Renderer::Get_Max_Textures_Per_Pass();++i)
	{
		Renderer::Set_Texture(i,render_state.Textures[i]);
	}

	DX8Wrapper::_Set_DX8_Transform(D3DTS_WORLD,render_state.world);
	DX8Wrapper::_Set_DX8_Transform(D3DTS_VIEW,render_state.view);


	if (!render_state.material->Get_Lighting())
		return;	//no point changing lights if they are ignored.
  //prevLight = render_state.lightsHash;

	if (render_state.LightEnable[0]) {
		DX8Wrapper::Set_DX8_Light(0,&render_state.Lights[0]);
		if (render_state.LightEnable[1]) {
			DX8Wrapper::Set_DX8_Light(1,&render_state.Lights[1]);
			if (render_state.LightEnable[2]) {
				DX8Wrapper::Set_DX8_Light(2,&render_state.Lights[2]);
				if (render_state.LightEnable[3]) {
					DX8Wrapper::Set_DX8_Light(3,&render_state.Lights[3]);
				}
				else {
					DX8Wrapper::Set_DX8_Light(3,nullptr);
				}
			}
			else {
				DX8Wrapper::Set_DX8_Light(2,nullptr);
			}
		}
		else {
			DX8Wrapper::Set_DX8_Light(1,nullptr);
		}
	}
	else {
		DX8Wrapper::Set_DX8_Light(0,nullptr);
	}


}

// ----------------------------------------------------------------------------

void SortingRendererClass::Flush_Sorting_Pool()
{
	if (!overlapping_node_count) return;

	SNAPSHOT_SAY(("SortingSystem - Flush"));

	const unsigned totalEntries = overlapping_polygon_count + overlapping_billboard_count;
	if (totalEntries == 0u)
	{
		for (unsigned node_id = 0u; node_id < overlapping_node_count; ++node_id)
		{
			SortingNodeStruct *state = overlapping_nodes[node_id];
			Release_Refs(state);
			clean_list.push_front(state);
		}
		overlapping_node_count = 0u;
		overlapping_polygon_count = 0u;
		overlapping_vertex_count = 0u;
		overlapping_billboard_count = 0u;
		sorting_billboard_pool.clear();
		return;
	}

	sort_entries.clear();
	sort_entries.reserve(totalEntries);

	TempIndexStruct *tis = nullptr;
	DynamicVBAccessClass *dyn_vb_access = nullptr;
	if (overlapping_polygon_count > 0u)
	{
		tis = Get_Temp_Index_Array(overlapping_polygon_count);

		unsigned vertexAllocCount = overlapping_vertex_count;
		if (DynamicVBAccessClass::Get_Default_Vertex_Count() < DEFAULT_SORTING_VERTEX_COUNT)
			vertexAllocCount = DEFAULT_SORTING_VERTEX_COUNT;
		if (overlapping_vertex_count > vertexAllocCount)
			vertexAllocCount = overlapping_vertex_count;
		WWASSERT(DEFAULT_SORTING_VERTEX_COUNT == 1 || vertexAllocCount <= DEFAULT_SORTING_VERTEX_COUNT);
		dyn_vb_access = W3DNEW DynamicVBAccessClass(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, vertexAllocCount);
		DynamicVBAccessClass::WriteLockClass lock(dyn_vb_access);
		VertexFormatXYZNDUV2 *dest_verts = (VertexFormatXYZNDUV2 *)lock.Get_Formatted_Vertex_Array();

		unsigned polygon_array_offset = 0u;
		unsigned vertex_array_offset = 0u;
		for (unsigned node_id = 0u; node_id < overlapping_node_count; ++node_id)
		{
			SortingNodeStruct *state = overlapping_nodes[node_id];
			if (state->is_billboard)
			{
				continue;
			}
			SortingVertexBufferClass *vertex_buffer = static_cast<SortingVertexBufferClass*>(state->sorting_state.vertex_buffers[0]);
			WWASSERT(vertex_buffer);
			VertexFormatXYZNDUV2 *src_verts = vertex_buffer->VertexBuffer;
			WWASSERT(src_verts);
			src_verts += state->sorting_state.vba_offset;
			src_verts += state->sorting_state.index_base_offset;
			src_verts += state->min_vertex_index;

			std::memcpy(dest_verts, src_verts, sizeof(VertexFormatXYZNDUV2) * state->vertex_count);
			dest_verts += state->vertex_count;

			// GeneralsX @bugfix Mr. Meeseeks 15/11/2026 RenderStateStruct stores world/view as transposed Matrix4x4
			const Matrix4x4 mtx = state->sorting_state.view.Transpose() * state->sorting_state.world.Transpose();

			SortingIndexBufferClass *index_buffer = static_cast<SortingIndexBufferClass*>(state->sorting_state.index_buffer);
			WWASSERT(index_buffer);
			unsigned short *indices = index_buffer->index_buffer;
			WWASSERT(indices);
			indices += state->start_index;
			indices += state->sorting_state.iba_offset;

			const bool simpleZ = (mtx[2][0] == 0.0f && mtx[2][1] == 0.0f && mtx[2][3] == 0.0f && mtx[2][2] == 1.0f);
			for (int i = 0; i < state->polygon_count; ++i)
			{
				const unsigned short idx1 = indices[i * 3] - state->min_vertex_index;
				const unsigned short idx2 = indices[i * 3 + 1] - state->min_vertex_index;
				const unsigned short idx3 = indices[i * 3 + 2] - state->min_vertex_index;
				const VertexFormatXYZNDUV2 *v1 = src_verts + idx1;
				const VertexFormatXYZNDUV2 *v2 = src_verts + idx2;
				const VertexFormatXYZNDUV2 *v3 = src_verts + idx3;
				const unsigned array_index = i + polygon_array_offset;
				TempIndexStruct *tis_ptr = tis + array_index;
				tis_ptr->tri.i = static_cast<unsigned short>(idx1 + vertex_array_offset);
				tis_ptr->tri.j = static_cast<unsigned short>(idx2 + vertex_array_offset);
				tis_ptr->tri.k = static_cast<unsigned short>(idx3 + vertex_array_offset);
				tis_ptr->idx = static_cast<unsigned short>(node_id);
				tis_ptr->z = simpleZ
					? ((v1->z + v2->z + v3->z) * (1.0f / 3.0f))
					: ((mtx[2][0] * (v1->x + v2->x + v3->x) +
						mtx[2][1] * (v1->y + v2->y + v3->y) +
						mtx[2][2] * (v1->z + v2->z + v3->z)) * (1.0f / 3.0f) + mtx[2][3]);
				DEBUG_ASSERTCRASH((!std::isnan(tis_ptr->z) && std::isfinite(tis_ptr->z)), ("Triangle has invalid center"));
				SortEntry entry;
				entry.sortKey = Float_To_Sortable_U32(tis_ptr->z);
				entry.itemIndex = array_index;
				entry.nodeId = static_cast<uint16_t>(node_id);
				entry.kind = 0u;
				sort_entries.push_back(entry);
			}

			polygon_array_offset += state->polygon_count;
			vertex_array_offset += state->vertex_count;
		}
	}

	if (overlapping_billboard_count > 0u)
	{
		for (unsigned node_id = 0u; node_id < overlapping_node_count; ++node_id)
		{
			SortingNodeStruct *state = overlapping_nodes[node_id];
			if (!state->is_billboard)
			{
				continue;
			}
			const unsigned baseOffset = state->billboard_offset;
			for (unsigned i = 0u; i < state->billboard_count; ++i)
			{
				const unsigned poolIdx = baseOffset + i;
				SortEntry entry;
				entry.sortKey = Float_To_Sortable_U32(sorting_billboard_pool[poolIdx].center[2]);
				entry.itemIndex = poolIdx;
				entry.nodeId = static_cast<uint16_t>(node_id);
				entry.kind = 1u;
				sort_entries.push_back(entry);
			}
		}
	}

	Radix_Sort_Entries(sort_entries, sort_entries_scratch);

	// Pre-pack sorted triangle indices in global back-to-front order so interleaved runs stay in order.
	sorted_tri_indices.clear();
	if (overlapping_polygon_count > 0u)
	{
		sorted_tri_indices.reserve(overlapping_polygon_count);
		tri_entry_slots.resize(sort_entries.size());
		for (size_t i = 0u; i < sort_entries.size(); ++i)
		{
			if (sort_entries[i].kind == 0u)
			{
				tri_entry_slots[i] = static_cast<uint32_t>(sorted_tri_indices.size());
				sorted_tri_indices.push_back(tis[sort_entries[i].itemIndex].tri);
			}
		}
	}

	constexpr unsigned MAX_INDEX_CHUNK = 65535u;
	constexpr unsigned MAX_TRIS_PER_CHUNK = MAX_INDEX_CHUNK / 3u;
	unsigned loadedChunkIndex = UINT32_MAX;
	DynamicIBAccessClass *dyn_ib_access = nullptr;

	size_t start = 0u;
	const size_t entryCount = sort_entries.size();
	while (start < entryCount)
	{
		// GeneralsX @performance Mr. Meeseeks 26/12/2026 Form sorted runs in O(N) with O(1) same-node fast path (removes O(N^2) prepass).
		const SortEntry &first = sort_entries[start];
		SortingNodeStruct *start_node = overlapping_nodes[first.nodeId];
		size_t end = start + 1u;
		uint16_t lastMatchedNodeId = first.nodeId;
		while (end < entryCount && sort_entries[end].kind == first.kind)
		{
			const uint16_t nextNodeId = sort_entries[end].nodeId;
			if (nextNodeId != lastMatchedNodeId)
			{
				SortingNodeStruct *next_node = overlapping_nodes[nextNodeId];
				if (!Same_Render_State(start_node->sorting_state, next_node->sorting_state))
				{
					break;
				}
				lastMatchedNodeId = nextNodeId;
			}
			++end;
		}

		Apply_Render_State(start_node->sorting_state);

		if (first.kind == 1u)
		{
			const unsigned int runCount = static_cast<unsigned int>(end - start);
			sorted_billboard_scratch.clear();
			sorted_billboard_scratch.reserve(runCount);
			for (size_t i = start; i < end; ++i)
			{
				sorted_billboard_scratch.push_back(sorting_billboard_pool[sort_entries[i].itemIndex]);
			}
			const unsigned int submitted = DX8Wrapper::Draw_Billboards_Instanced(sorted_billboard_scratch.data(), runCount);
			if (submitted < runCount)
			{
				// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Recover any rejected billboard suffix via DrawPrimitiveUP fallback.
				DX8Wrapper::Draw_Billboards_Fallback(sorted_billboard_scratch.data() + submitted, runCount - submitted);
			}
		}
		else
		{
			uint32_t triStart = tri_entry_slots[start];
			const uint32_t triEnd = triStart + static_cast<uint32_t>(end - start);
			while (triStart < triEnd)
			{
				const unsigned chunkIdx = triStart / MAX_TRIS_PER_CHUNK;
				const unsigned chunkBase = chunkIdx * MAX_TRIS_PER_CHUNK;
				const unsigned chunkTriCount = std::min(MAX_TRIS_PER_CHUNK, overlapping_polygon_count - chunkBase);
				if (chunkIdx != loadedChunkIndex)
				{
					delete dyn_ib_access;
					dyn_ib_access = W3DNEW DynamicIBAccessClass(BUFFER_TYPE_DYNAMIC_DX8, chunkTriCount * 3u);
					{
						DynamicIBAccessClass::WriteLockClass lock(dyn_ib_access);
						ShortVectorIStruct *dst = (ShortVectorIStruct *)lock.Get_Index_Array();
						std::memcpy(dst, sorted_tri_indices.data() + chunkBase, chunkTriCount * sizeof(ShortVectorIStruct));
					}
					loadedChunkIndex = chunkIdx;
				}
				const unsigned localStart = triStart - chunkBase;
				const unsigned drawTris = std::min(triEnd - triStart, chunkTriCount - localStart);
				Renderer::Set_Index_Buffer(*dyn_ib_access, 0);
				Renderer::Set_Vertex_Buffer(*dyn_vb_access);
				Renderer::Apply_Render_State_Changes();
				Renderer::Draw_Triangles(localStart * 3u, drawTris, 0, overlapping_vertex_count);
				triStart += drawTris;
			}
		}

		start = end;
	}

	delete dyn_ib_access;
	delete dyn_vb_access;

	// Release all references and return nodes back to the clean list for the frame...
	for (unsigned node_id = 0u; node_id < overlapping_node_count; ++node_id)
	{
		SortingNodeStruct *state = overlapping_nodes[node_id];
		Release_Refs(state);
		clean_list.push_front(state);
	}
	overlapping_node_count = 0u;
	overlapping_polygon_count = 0u;
	overlapping_vertex_count = 0u;
	overlapping_billboard_count = 0u;
	sorting_billboard_pool.clear();

	SNAPSHOT_SAY(("SortingSystem - Done flushing"));
}

// ----------------------------------------------------------------------------

void SortingRendererClass::Flush()
{
	WWPROFILE("SortingRenderer::Flush");
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Sorting renderer flush timer
	GeneralsX::Diagnostics::PerfStats::ScopedNsTimer perfTimer(&GeneralsX::Diagnostics::PerfStats::addSortingNs);
	Matrix4x4 old_view;
	Matrix4x4 old_world;
	Renderer::Get_Transform(RenderTransform_View,old_view);
	Renderer::Get_Transform(RenderTransform_World,old_world);

	// TheSuperHackers @perf stephanmeesters 04/07/2026
	// Splice nodes that have no bounding information (Z=0.0) at the correct location into the sorted list.
	SortingNodeStructList::iterator node = sorted_list.begin();
	while (node != sorted_list.end() && (*node)->transformed_center.Z > 0.0f) {
		++node;
	}
	sorted_list.splice(node, unsorted_list);

	while (!sorted_list.empty()) {
		SortingNodeStruct* state = sorted_list.front();
		sorted_list.pop_front();

		if (state->is_billboard ||
			((state->sorting_state.index_buffer_type==BUFFER_TYPE_SORTING || state->sorting_state.index_buffer_type==BUFFER_TYPE_DYNAMIC_SORTING) &&
			(state->sorting_state.vertex_buffer_types[0]==BUFFER_TYPE_SORTING || state->sorting_state.vertex_buffer_types[0]==BUFFER_TYPE_DYNAMIC_SORTING))) {
			Insert_To_Sorting_Pool(state);
		}
		else {
			DX8Wrapper::Set_Render_State(state->sorting_state);
			Renderer::Draw_Triangles(state->start_index,state->polygon_count,state->min_vertex_index,state->vertex_count);
			DX8Wrapper::Release_Render_State();
			Release_Refs(state);
			clean_list.push_front(state);
		}
	}

	bool old_enable=DX8Wrapper::_Is_Triangle_Draw_Enabled();
	DX8Wrapper::_Enable_Triangle_Draw(_EnableTriangleDraw);
	Flush_Sorting_Pool();
	DX8Wrapper::_Enable_Triangle_Draw(old_enable);

	Renderer::Set_Index_Buffer(nullptr,0);
	Renderer::Set_Vertex_Buffer(nullptr);
	total_sorting_vertices=0;

	DynamicIBAccessClass::_Reset(false);
	DynamicVBAccessClass::_Reset(false);


	Renderer::Set_Transform(RenderTransform_View,old_view);
	Renderer::Set_Transform(RenderTransform_World,old_world);

}

// ----------------------------------------------------------------------------

void SortingRendererClass::Deinit()
{
	//
	//	Flush the sorted list
	//
	while (!sorted_list.empty()) {
		delete sorted_list.front();
		sorted_list.pop_front();
	}

	//
	//	Flush the unsorted list
	//
	while (!unsorted_list.empty()) {
		delete unsorted_list.front();
		unsorted_list.pop_front();
	}

	//
	//	Flush the clean list
	//
	while (!clean_list.empty()) {
		delete clean_list.front();
		clean_list.pop_front();
	}

	delete[] temp_index_array;
	temp_index_array=nullptr;
	temp_index_array_count=0;
	std::vector<GeneralsX::Graphics::BillboardInstance>().swap(sorting_billboard_pool);
	std::vector<GeneralsX::Graphics::BillboardInstance>().swap(sorted_billboard_scratch);
	std::vector<SortEntry>().swap(sort_entries);
	std::vector<SortEntry>().swap(sort_entries_scratch);
	std::vector<ShortVectorIStruct>().swap(sorted_tri_indices);
	std::vector<uint32_t>().swap(tri_entry_slots);
}
