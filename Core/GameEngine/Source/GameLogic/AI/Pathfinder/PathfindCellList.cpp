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

#include "PreRTS.h"
#include "GameLogic/Pathfinder/PathfindCell.h"
#include "GameLogic/Pathfinder/PathfindCellList.h"

Bool PathfindCellList::canReverseSort(PathfindCell& currentCell) const
{
	if (m_head && m_tail)
		return m_head->getTotalCostDifference(currentCell) > m_tail->getTotalCostDifference(currentCell);

	return false;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 7.2 contiguous 4-ary min-heap open list implementation
#if RETAIL_COMPATIBLE_PATHFINDING
void PathfindOpenList::reset(PathfindCell *newHead)
{
	m_heap.clear();
	m_nextSeq = 0u;
	if (newHead)
	{
		push(newHead, false);
	}
}
#endif

void PathfindOpenList::push(PathfindCell *cell, Bool useFixedPriority)
{
	PathfindCellInfo *info = cell->m_info;
	DEBUG_ASSERTCRASH(info, ("Has to have info."));

	if (m_heap.capacity() == 0)
	{
		m_heap.reserve(256);
	}

	const uint64_t seq = m_nextSeq++;
	uint64_t key;
	if (useFixedPriority)
	{
		// Exact match with PathfindCell::hasHigherPriority: lower totalCost, then higher costSoFar, then FIFO.
		key = (static_cast<uint64_t>(info->m_totalCost) << 48)
			| (static_cast<uint64_t>(0xFFFFu - info->m_costSoFar) << 32)
			| (seq & 0xFFFFFFFFull);
	}
	else
	{
		// Exact match with retail insertion sort: lower totalCost, then FIFO.
		key = (static_cast<uint64_t>(info->m_totalCost) << 48)
			| (seq & 0xFFFFFFFFFFFFull);
	}

	const size_t idx = m_heap.size();
	m_heap.push_back(Entry{ key, cell });
	info->m_openHeapIndex = static_cast<Int>(idx);
	siftUp(idx);
}

void PathfindOpenList::remove(PathfindCell *cell)
{
	PathfindCellInfo *info = cell->m_info;
	DEBUG_ASSERTCRASH(info, ("Has to have info."));

	const Int idxSigned = info->m_openHeapIndex;
	DEBUG_ASSERTCRASH(idxSigned >= 0 && static_cast<size_t>(idxSigned) < m_heap.size() && m_heap[idxSigned].cell == cell,
		("PathfindOpenList::remove heap index mismatch."));

	if (idxSigned < 0 || static_cast<size_t>(idxSigned) >= m_heap.size() || m_heap[idxSigned].cell != cell)
	{
		return;
	}

	const size_t idx = static_cast<size_t>(idxSigned);
	info->m_openHeapIndex = -1;
	info->m_open = false;
	info->m_nextOpen = nullptr;
	info->m_prevOpen = nullptr;

	const Entry last = m_heap.back();
	m_heap.pop_back();

	if (idx < m_heap.size())
	{
		m_heap[idx] = last;
		last.cell->m_info->m_openHeapIndex = static_cast<Int>(idx);
		if (idx > 0 && last.key < m_heap[(idx - 1u) >> 2].key)
		{
			siftUp(idx);
		}
		else
		{
			siftDown(idx);
		}
	}
}

void PathfindOpenList::siftUp(size_t idx)
{
	const Entry item = m_heap[idx];
	while (idx > 0)
	{
		const size_t parent = (idx - 1u) >> 2;
		if (item.key >= m_heap[parent].key)
		{
			break;
		}
		m_heap[idx] = m_heap[parent];
		m_heap[idx].cell->m_info->m_openHeapIndex = static_cast<Int>(idx);
		idx = parent;
	}
	m_heap[idx] = item;
	item.cell->m_info->m_openHeapIndex = static_cast<Int>(idx);
}

void PathfindOpenList::siftDown(size_t idx)
{
	const size_t count = m_heap.size();
	const Entry item = m_heap[idx];
	for (;;)
	{
		const size_t firstChild = (idx << 2) + 1u;
		if (firstChild >= count)
		{
			break;
		}
		const size_t endChild = (firstChild + 4u < count) ? (firstChild + 4u) : count;
		size_t bestChild = firstChild;
		uint64_t bestKey = m_heap[firstChild].key;
		for (size_t c = firstChild + 1u; c < endChild; ++c)
		{
			if (m_heap[c].key < bestKey)
			{
				bestKey = m_heap[c].key;
				bestChild = c;
			}
		}
		if (bestKey >= item.key)
		{
			break;
		}
		m_heap[idx] = m_heap[bestChild];
		m_heap[idx].cell->m_info->m_openHeapIndex = static_cast<Int>(idx);
		idx = bestChild;
	}
	m_heap[idx] = item;
	item.cell->m_info->m_openHeapIndex = static_cast<Int>(idx);
}
