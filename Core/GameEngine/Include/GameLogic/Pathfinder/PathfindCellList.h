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

#pragma once

#include <cstdint>
#include <vector>

class PathfindCell;

// TheSuperHackers @info The PathfindCellList class acts as a new management class for the pathfindcell closed list
class PathfindCellList
{
	friend class PathfindCell;

public:
	PathfindCellList() : m_head(nullptr), m_tail(nullptr) {}

#if RETAIL_COMPATIBLE_PATHFINDING
	void reset(PathfindCell* newHead = nullptr) { m_head = newHead; m_tail = nullptr; }
#else
	void reset() { m_head = nullptr; m_tail = nullptr; }
#endif

	PathfindCell* getHead() const { return m_head; }

	Bool empty() const { return m_head == nullptr; }

	Bool canReverseSort(PathfindCell& currentCell) const;

private:
	PathfindCell* m_head;
	PathfindCell* m_tail;
};

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 7.2 contiguous 4-ary min-heap open list with exact FIFO tie-breaking
class PathfindOpenList
{
	friend class PathfindCell;

public:
	struct Entry
	{
		uint64_t key;
		PathfindCell *cell;
	};

	PathfindOpenList() : m_nextSeq(0u) {}

	void reset()
	{
		m_heap.clear();
		m_nextSeq = 0u;
	}

#if RETAIL_COMPATIBLE_PATHFINDING
	void reset(PathfindCell *newHead);
#endif

	PathfindCell *getHead() const { return m_heap.empty() ? nullptr : m_heap[0].cell; }

	Bool empty() const { return m_heap.empty(); }

	size_t size() const { return m_heap.size(); }

	PathfindCell *at(size_t i) const { return m_heap[i].cell; }

	void push(PathfindCell *cell, Bool useFixedPriority);
	void remove(PathfindCell *cell);

private:
	void siftUp(size_t idx);
	void siftDown(size_t idx);

	std::vector<Entry> m_heap;
	uint64_t m_nextSeq;
};
