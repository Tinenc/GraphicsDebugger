/******************************************************************************
 * The MIT License (MIT)
 *
 * Copyright (c) 2016-2026 Baldur Karlsson
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 ******************************************************************************/

#include "d3d12_resources.h"
#include <algorithm>
#include "driver/shaders/dxbc/dxbc_reflect.h"
#include "driver/shaders/dxil/dxil_bytecode.h"
#include "driver/shaders/dxil/dxil_metadata.h"
#include "replay/replay_timing.h"
#include "d3d12_command_list.h"
#include "d3d12_command_queue.h"
#include "d3d12_rootsig.h"
#include "d3d12_shader_cache.h"

GPUAddressRangeTracker WrappedID3D12Resource::m_Addresses;
std::map<WrappedID3D12PipelineState::DXBCKey, WrappedID3D12Shader *> WrappedID3D12Shader::m_Shaders;

rdcstr WrappedID3D12Shader::GetMemoryAudit()
{
  uint64_t bytecode = 0, containers = 0, dxil = 0, reflection = 0, sources = 0;
  uint32_t parsed = 0, programs = 0;
  for(const auto &entry : m_Shaders)
  {
    const ShaderEntry *shader = entry.second;
    bytecode += shader->m_Bytecode.capacity();
    if(shader->m_DXBCFile)
    {
      parsed++;
      containers += shader->m_DXBCFile->GetRetainedByteStorage();
      const DXIL::Program *program = shader->m_DXBCFile->GetDXILByteCode();
      if(program)
      {
        programs++;
        dxil += program->GetRetainedStorageBytes();
      }
    }
    if(shader->m_Details)
    {
      reflection += shader->m_Details->rawBytes.capacity();
      for(const ShaderSourceFile &file : shader->m_Details->debugInfo.files)
        sources += file.contents.capacity();
    }
  }
  return StringFormat::Fmt(
      "api=D3D12ShaderMemory shaders=%zu parsed=%u dxilPrograms=%u bytecodeCapacity=%llu "
      "containerByteCapacity=%llu dxilByteArenaDisassemblyCapacity=%llu "
      "reflectionRawCapacity=%llu sourceTextCapacity=%llu nestedArraysExcluded=1",
      m_Shaders.size(), parsed, programs, (unsigned long long)bytecode,
      (unsigned long long)containers, (unsigned long long)dxil, (unsigned long long)reflection,
      (unsigned long long)sources);
}
bool WrappedID3D12Shader::m_InternalResources = false;
int32_t WrappedID3D12CommandAllocator::m_ResetEnabled = 1;

const GUID RENDERDOC_ID3D12ShaderGUID_ShaderDebugMagicValue = RENDERDOC_ShaderDebugMagicValue_struct;

#undef D3D12_TYPE_MACRO
#define D3D12_TYPE_MACRO(iface) WRAPPED_POOL_INST(CONCAT(Wrapped, iface));

ALL_D3D12_TYPES;

D3D12ResourceType TryIdentifyTypeByPtr(ID3D12Object *ptr)
{
  if(ptr == NULL)
    return Resource_Unknown;

#undef D3D12_TYPE_MACRO
#define D3D12_TYPE_MACRO(iface)         \
  if(UnwrapHelper<iface>::IsAlloc(ptr)) \
    return UnwrapHelper<iface>::GetTypeEnum();

  ALL_D3D12_TYPES;

  if(WrappedID3D12GraphicsCommandList::IsAlloc(ptr))
    return Resource_GraphicsCommandList;
  if(WrappedID3D12CommandQueue::IsAlloc(ptr))
    return Resource_CommandQueue;
  if(D3D12AccelerationStructure::IsAlloc(ptr))
    return Resource_AccelerationStructure;

  RDCERR("Unknown type for ptr 0x%p", ptr);

  return Resource_Unknown;
}

D3D12ResourceType IdentifyTypeByPtr(ID3D12Object *ptr)
{
  D3D12ResourceType ret = TryIdentifyTypeByPtr(ptr);

  if(ret == Resource_Unknown)
    RDCERR("Unknown type for ptr 0x%p", ptr);

  return ret;
}

TrackedResource12 *GetTracked(ID3D12Object *ptr)
{
  if(ptr == NULL)
    return NULL;

  return (TrackedResource12 *)(WrappedDeviceChild12<ID3D12DeviceChild> *)ptr;
}

template <>
ID3D12Object *Unwrap(ID3D12Object *ptr)
{
  if(ptr == NULL)
    return NULL;

  if(WrappedID3D12GraphicsCommandList::IsAlloc(ptr))
    return (ID3D12Object *)(((WrappedID3D12GraphicsCommandList *)ptr)->GetReal());
  if(WrappedID3D12CommandQueue::IsAlloc(ptr))
    return (ID3D12Object *)(((WrappedID3D12CommandQueue *)ptr)->GetReal());

  return ((WrappedDeviceChild12<ID3D12DeviceChild> *)ptr)->GetReal();
}

template <>
ResourceId GetResID(ID3D12Object *ptr)
{
  if(ptr == NULL)
    return ResourceId();

  if(WrappedID3D12GraphicsCommandList::IsAlloc(ptr))
    return ((WrappedID3D12GraphicsCommandList *)ptr)->GetResourceID();
  if(WrappedID3D12CommandQueue::IsAlloc(ptr))
    return ((WrappedID3D12CommandQueue *)ptr)->GetResourceID();

  return GetTracked(ptr)->GetResourceID();
}

template <>
D3D12ResourceRecord *GetRecord(ID3D12Object *ptr)
{
  if(ptr == NULL)
    return NULL;

  if(WrappedID3D12GraphicsCommandList::IsAlloc(ptr))
    return ((WrappedID3D12GraphicsCommandList *)ptr)->GetResourceRecord();
  if(WrappedID3D12CommandQueue::IsAlloc(ptr))
    return ((WrappedID3D12CommandQueue *)ptr)->GetResourceRecord();

  return GetTracked(ptr)->GetResourceRecord();
}

template <>
ResourceId GetResID(ID3D12DeviceChild *ptr)
{
  return GetResID((ID3D12Object *)ptr);
}

template <>
ResourceId GetResID(ID3D12Pageable *ptr)
{
  return GetResID((ID3D12Object *)ptr);
}

template <>
D3D12ResourceRecord *GetRecord(ID3D12DeviceChild *ptr)
{
  return GetRecord((ID3D12Object *)ptr);
}
template <>
ID3D12DeviceChild *Unwrap(ID3D12DeviceChild *ptr)
{
  return (ID3D12DeviceChild *)Unwrap((ID3D12Object *)ptr);
}

WRAPPED_POOL_INST(D3D12AccelerationStructure);

D3D12AccelerationStructure::D3D12AccelerationStructure(
    ResourceId id, WrappedID3D12Device *wrappedDevice, WrappedID3D12Resource *bufferRes,
    D3D12BufferOffset bufferOffset, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE type,
    UINT64 byteSize)
    : WrappedDeviceChild12(id, NULL, wrappedDevice),
      m_asbWrappedResource(bufferRes),
      m_asbWrappedResourceBufferOffset(bufferOffset),
      type(type),
      byteSize(byteSize)
{
}

D3D12AccelerationStructure::~D3D12AccelerationStructure()
{
  SAFE_RELEASE(buildData);
  Shutdown();
}

WrappedID3D12Heap::WrappedID3D12Heap(ResourceId id, ID3D12Heap *real, WrappedID3D12Device *device)
    : WrappedDeviceChild12(id, real, device)
{
  D3D12_HEAP_DESC desc = GetDesc();
  if((desc.Flags & D3D12_HEAP_FLAG_DENY_BUFFERS) == 0)
  {
    D3D12_RESOURCE_DESC resDesc = {};
    resDesc.Width = GetDesc().SizeInBytes;
    resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resDesc.Height = 1;
    resDesc.DepthOrArraySize = 1;
    resDesc.MipLevels = 1;
    resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resDesc.SampleDesc.Count = 1;

    if(desc.Flags & D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER)
      resDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;

    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    if(desc.Properties.Type == D3D12_HEAP_TYPE_UPLOAD)
      state = D3D12_RESOURCE_STATE_GENERIC_READ;
    else if(desc.Properties.Type == D3D12_HEAP_TYPE_READBACK)
      state = D3D12_RESOURCE_STATE_COPY_DEST;

    HRESULT hr = device->GetReal()->CreatePlacedResource(
        real, 0, &resDesc, state, NULL, __uuidof(ID3D12Resource), (void **)&m_WholeMem);

    RDCASSERT(SUCCEEDED(hr));
  }
}

bool WrappedID3D12Resource::CreateAccStruct(ResourceId id, D3D12BufferOffset bufferOffset,
                                            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE type,
                                            UINT64 byteSize, D3D12AccelerationStructure **accStruct)
{
  SCOPED_LOCK(m_accStructResourcesCS);
  auto existing = m_accelerationStructMap.find(bufferOffset);
  if(existing != m_accelerationStructMap.end())
  {
    if(IsCaptureMode(m_pDevice->GetState()))
      RDCASSERTEQUAL((uint32_t)existing->second->Release(), 0);
    m_accelerationStructMap.erase(existing);
  }

  m_accelerationStructMap[bufferOffset] =
      new D3D12AccelerationStructure(id, m_pDevice, this, bufferOffset, type, byteSize);

  *accStruct = m_accelerationStructMap[bufferOffset];

  if(IsCaptureMode(m_pDevice->GetState()))
    DeleteOverlappingAccStructsInRangeAtOffset(bufferOffset);

  return true;
}

WrappedID3D12Resource::~WrappedID3D12Resource()
{
  SAFE_RELEASE(m_Pageable);
  SAFE_RELEASE(m_Heap);

  // perform an implicit unmap on release
  if(GetResourceRecord())
  {
    D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;
    size_t mapcount = GetResourceRecord()->m_MapsCount;

    // may not have a map if e.g. no pointer was requested
    for(size_t i = 0; i < mapcount; i++)
    {
      if(map[i].refcount > 0)
      {
        m_pDevice->Unmap(this, (UINT)i, map[i].realPtr, NULL);

        FreeAlignedBuffer(map[i].shadowPtr);
        map[i].realPtr = NULL;
        map[i].shadowPtr = NULL;
      }
    }
  }

  // release all ASs during capture. During replay these will be destroyed themselves
  if(IsCaptureMode(m_pDevice->GetState()))
  {
    for(auto it = m_accelerationStructMap.begin(); it != m_accelerationStructMap.end(); ++it)
      SAFE_RELEASE(it->second);
  }

  m_pDevice->GetResourceManager()->RemovePlacedResource(GetResourceID());
  m_pDevice->UnregisterPlacedResource(GetResourceID());

  if(IsReplayMode(m_pDevice->GetState()))
    m_pDevice->RemoveReplayResource(GetResourceID());

  // assuming only valid for buffers
  if(m_pReal->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
  {
    m_Addresses.RemoveFrom(m_pReal->GetGPUVirtualAddress(), GetResourceID());
  }

  Shutdown();

  m_ID = ResourceId();
}

byte *WrappedID3D12Resource::GetMap(UINT Subresource)
{
  D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;
  size_t mapcount = GetResourceRecord()->m_MapsCount;

  if(Subresource < mapcount)
    return map[Subresource].realPtr;

  return NULL;
}

byte *WrappedID3D12Resource::GetShadow(UINT Subresource)
{
  D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;

  return map[Subresource].shadowPtr;
}

void WrappedID3D12Resource::AllocShadow(UINT Subresource, size_t size)
{
  D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;

  if(map[Subresource].shadowPtr == NULL)
    map[Subresource].shadowPtr = AllocAlignedBuffer(size);
}

void WrappedID3D12Resource::FreeShadow()
{
  SCOPED_LOCK(GetResourceRecord()->m_MapLock);

  D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;
  size_t mapcount = GetResourceRecord()->m_MapsCount;

  for(size_t i = 0; i < mapcount; i++)
  {
    FreeAlignedBuffer(map[i].shadowPtr);
    map[i].shadowPtr = NULL;
  }
}

void WrappedID3D12Resource::LockMaps()
{
  GetResourceRecord()->m_MapLock.Lock();
}

void WrappedID3D12Resource::UnlockMaps()
{
  GetResourceRecord()->m_MapLock.Unlock();
}

WriteSerialiser &WrappedID3D12Resource::GetThreadSerialiser()
{
  return m_pDevice->GetThreadSerialiser();
}

size_t WrappedID3D12Resource::DeleteOverlappingAccStructsInRangeAtOffset(D3D12BufferOffset bufferOffset)
{
  SCOPED_LOCK(m_accStructResourcesCS);

  if(!m_accelerationStructMap.empty())
  {
    rdcarray<D3D12BufferOffset> toBeDeleted;
    uint64_t accStructAtOffsetSize = m_accelerationStructMap[bufferOffset]->Size();

    for(const rdcpair<D3D12BufferOffset, D3D12AccelerationStructure *> &accStructAtOffset :
        m_accelerationStructMap)
    {
      if(accStructAtOffset.first == bufferOffset)
      {
        continue;
      }

      if(accStructAtOffset.first < bufferOffset &&
         (accStructAtOffset.first + accStructAtOffset.second->Size()) > bufferOffset)
      {
        toBeDeleted.push_back(accStructAtOffset.first);
      }

      if(accStructAtOffset.first > bufferOffset &&
         (bufferOffset + accStructAtOffsetSize) > accStructAtOffset.first)
      {
        toBeDeleted.push_back(accStructAtOffset.first);
      }
    }

    for(D3D12BufferOffset deleting : toBeDeleted)
    {
      DeleteAccStructAtOffset(deleting);
    }

    return toBeDeleted.size();
  }

  return 0;
}

HRESULT STDMETHODCALLTYPE WrappedID3D12Resource::Map(UINT Subresource,
                                                     const D3D12_RANGE *pReadRange, void **ppData)
{
  // don't care about maps without returned pointers - we'll just intercept the WriteToSubresource
  // calls
  if(ppData == NULL)
    return m_pReal->Map(Subresource, pReadRange, ppData);

  void *mapPtr = NULL;

  // pass a NULL range as we might want to read from the whole range
  HRESULT hr = m_pReal->Map(Subresource, NULL, &mapPtr);

  *ppData = mapPtr;

  if(SUCCEEDED(hr) && GetResourceRecord())
  {
    SCOPED_LOCK(GetResourceRecord()->m_MapLock);

    D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;

    map[Subresource].realPtr = (byte *)mapPtr;
    map[Subresource].refcount++;

    // on the first map, register this so we can flush any updates in case it's left persistent
    if(map[Subresource].refcount == 1)
      m_pDevice->Map(this, Subresource);
  }

  return hr;
}

void STDMETHODCALLTYPE WrappedID3D12Resource::Unmap(UINT Subresource, const D3D12_RANGE *pWrittenRange)
{
  if(GetResourceRecord())
  {
    D3D12ResourceRecord::MapData *map = GetResourceRecord()->m_Maps;

    {
      SCOPED_LOCK(GetResourceRecord()->m_MapLock);

      // may not have a ref at all if e.g. no pointer was requested
      if(map[Subresource].refcount >= 1)
      {
        map[Subresource].refcount--;

        if(map[Subresource].refcount == 0)
        {
          m_pDevice->Unmap(this, Subresource, map[Subresource].realPtr, pWrittenRange);

          FreeAlignedBuffer(map[Subresource].shadowPtr);
          map[Subresource].realPtr = NULL;
          map[Subresource].shadowPtr = NULL;
        }
      }
    }
  }

  return m_pReal->Unmap(Subresource, pWrittenRange);
}

HRESULT STDMETHODCALLTYPE WrappedID3D12Resource::WriteToSubresource(UINT DstSubresource,
                                                                    const D3D12_BOX *pDstBox,
                                                                    const void *pSrcData,
                                                                    UINT SrcRowPitch,
                                                                    UINT SrcDepthPitch)
{
  HRESULT ret;

  SERIALISE_TIME_CALL(ret = m_pReal->WriteToSubresource(DstSubresource, pDstBox, pSrcData,
                                                        SrcRowPitch, SrcDepthPitch));

  if(GetResourceRecord())
  {
    m_pDevice->WriteToSubresource(this, DstSubresource, pDstBox, pSrcData, SrcRowPitch,
                                  SrcDepthPitch);
  }

  return ret;
}

bool WrappedID3D12Resource::GetAccStructIfExist(D3D12BufferOffset bufferOffset,
                                                D3D12AccelerationStructure **accStruct)
{
  SCOPED_LOCK(m_accStructResourcesCS);
  bool found = false;

  if(m_accelerationStructMap.find(bufferOffset) != m_accelerationStructMap.end())
  {
    found = true;
    if(accStruct)
    {
      *accStruct = m_accelerationStructMap[bufferOffset];
    }
  }

  return found;
}

bool WrappedID3D12Resource::DeleteAccStructAtOffset(D3D12BufferOffset bufferOffset)
{
  SCOPED_LOCK(m_accStructResourcesCS);
  D3D12AccelerationStructure *accStruct = NULL;
  if(GetAccStructIfExist(bufferOffset, &accStruct))
  {
    RDCASSERTEQUAL((uint32_t)accStruct->Release(), 0);
    m_accelerationStructMap.erase(bufferOffset);

    return true;
  }

  return false;
}

void WrappedID3D12Resource::RefBuffers(D3D12ResourceManager *rm)
{
  // only buffers go into m_Addresses
  for(ResourceId id : m_Addresses.GetIDs())
    rm->MarkResourceFrameReferenced(id, eFrameRef_Read);
}

void WrappedID3D12Resource::GetMappableIDs(D3D12ResourceManager *rm,
                                           const std::unordered_set<ResourceId> &refdIDs,
                                           std::unordered_set<ResourceId> &mappableIDs)
{
  for(ResourceId id : m_Addresses.GetIDs())
  {
    if(refdIDs.find(id) != refdIDs.end())
    {
      WrappedID3D12Resource *resource = (WrappedID3D12Resource *)rm->GetResource(id);
      mappableIDs.insert(resource->GetMappableID());
    }
  }
}

rdcarray<ID3D12Resource *> WrappedID3D12Resource::AddRefBuffersBeforeCapture(D3D12ResourceManager *rm)
{
  rdcarray<ID3D12Resource *> ret;

  rdcarray<GPUAddressRange> addresses = m_Addresses.GetAddresses();

  for(size_t i = 0; i < addresses.size(); i++)
  {
    ID3D12Resource *resource = (ID3D12Resource *)rm->GetResource(addresses[i].id);
    if(resource)
    {
      resource->AddRef();
      ret.push_back(resource);
    }
  }

  return ret;
}

void WrappedID3D12DescriptorHeap::MarkMutableIndex(uint32_t index)
{
  if(index < numDescriptors && IsLoading(m_pDevice->GetState()))
    RecordReplayReadReference(index, descriptors[index]);
  if(!mutableDescriptorBitmask)
    return;

  mutableDescriptorBitmask[index / 64] |= (1ULL << (index % 64));
}

void D3D12DescriptorRestoreTracker::Reset(uint32_t descriptorCount)
{
  m_DescriptorCount = descriptorCount;
  m_DirtyDescriptorCount = 0;
  m_DirtyBlocks.clear();
  // One bit represents 64 descriptors, so each mask word covers 4096 descriptors.
  m_DirtyBlockMask.resize(size_t((uint64_t(descriptorCount) + 4095) / 4096));
  if(!m_DirtyBlockMask.empty())
    RDCEraseMem(m_DirtyBlockMask.data(), m_DirtyBlockMask.byteSize());
}

bool D3D12SubtractDescriptorRanges(uint32_t count,
                                  const rdcarray<D3D12DescriptorRestoreRange> &copies,
                                  const rdcarray<D3D12DescriptorRestoreRange> &excluded,
                                  rdcarray<D3D12DescriptorRestoreRange> &result)
{
  const auto valid = [count](const rdcarray<D3D12DescriptorRestoreRange> &ranges) {
    uint64_t end = 0;
    for(const auto &range : ranges)
    {
      if(!range.count || range.first < end || uint64_t(range.first) + range.count > count)
        return false;
      end = uint64_t(range.first) + range.count;
    }
    return true;
  };
  result = copies;
  if(!valid(copies) || !valid(excluded))
    return false;
  rdcarray<D3D12DescriptorRestoreRange> filtered;
  size_t next = 0;
  for(const auto &copy : copies)
  {
    uint32_t first = copy.first, end = copy.first + copy.count;
    while(next < excluded.size() && uint64_t(excluded[next].first) + excluded[next].count <= first)
      next++;
    for(size_t i = next; i < excluded.size() && excluded[i].first < end; i++)
    {
      if(excluded[i].first > first)
        filtered.push_back({first, excluded[i].first - first});
      first = RDCMIN(end, excluded[i].first + excluded[i].count);
      if(first == end)
        break;
    }
    if(first < end)
      filtered.push_back({first, end - first});
  }
  result.swap(filtered);
  return true;
}

void D3D12DescriptorRestoreTracker::MarkRange(uint32_t first, uint32_t count)
{
  if(first >= m_DescriptorCount || count == 0)
    return;

  // Clamp before adding so a malformed count cannot wrap the end index.
  const uint32_t last = first + RDCMIN(count, m_DescriptorCount - first) - 1;
  for(uint32_t block = first / 64; block <= last / 64; block++)
  {
    const uint64_t bit = 1ULL << (block % 64);
    uint64_t &mask = m_DirtyBlockMask[block / 64];
    if((mask & bit) == 0)
    {
      mask |= bit;
      m_DirtyBlocks.push_back(block);
      m_DirtyDescriptorCount += RDCMIN(64U, m_DescriptorCount - block * 64);
    }
  }
}

void D3D12DescriptorRestoreTracker::GetRanges(rdcarray<D3D12DescriptorRestoreRange> &ranges)
{
  ranges.clear();
  if(m_DirtyBlocks.empty())
    return;

  std::sort(m_DirtyBlocks.begin(), m_DirtyBlocks.end());
  for(uint32_t block : m_DirtyBlocks)
  {
    const uint32_t first = block * 64;
    const uint32_t count = RDCMIN(64U, m_DescriptorCount - first);
    if(!ranges.empty() && ranges.back().first + ranges.back().count == first)
      ranges.back().count += count;
    else
      ranges.push_back({first, count});
  }
}

void D3D12DescriptorRestoreTracker::ClearDirty()
{
  for(uint32_t block : m_DirtyBlocks)
    m_DirtyBlockMask[block / 64] &= ~(1ULL << (block % 64));
  m_DirtyBlocks.clear();
  m_DirtyDescriptorCount = 0;
}

void WrappedID3D12DescriptorHeap::MarkReplayDirtyRange(uint32_t first, uint32_t count)
{
  if(m_ReplayUAVIndexReady)
    UpdateReplayUAVIndex(first, count);

  if(m_InitialDescriptorSource == NULL || m_RestoringInitialDescriptors)
    return;

  m_InitialDescriptorDirty.MarkRange(first, count);
}

void D3D12ReplayUAVIndex::EraseRange(uint32_t first, uint32_t count)
{
  auto begin = m_Descriptors.lower_bound(first);
  auto end = uint64_t(first) + count > UINT_MAX ? m_Descriptors.end()
                                               : m_Descriptors.lower_bound(first + count);
  m_Descriptors.erase(begin, end);
}

void D3D12ReplayUAVIndex::Set(uint32_t index, ResourceId resource, ResourceId counter)
{
  m_Descriptors[index] = {resource, counter};
}

void D3D12ReplayUAVIndex::Gather(uint32_t first, uint32_t count,
                              std::set<ResourceId> &resources) const
{
  const uint64_t end = uint64_t(first) + count;
  for(auto it = m_Descriptors.lower_bound(first);
      it != m_Descriptors.end() && it->first < end; ++it)
  {
    if(it->second.first != ResourceId())
      resources.insert(it->second.first);
    if(it->second.second != ResourceId())
      resources.insert(it->second.second);
  }
}

void WrappedID3D12DescriptorHeap::UpdateReplayUAVIndex(uint32_t first, uint32_t count)
{
  if(first >= numDescriptors)
    return;
  count = RDCMIN(count, numDescriptors - first);
  m_ReplayUAVDescriptors.EraseRange(first, count);
  for(uint32_t i = first; i < first + count; i++)
  {
    if(descriptors[i].GetType() == D3D12DescriptorType::UAV)
      m_ReplayUAVDescriptors.Set(i, descriptors[i].GetResResourceId(),
                                descriptors[i].GetCounterResourceId());
  }
}

bool WrappedID3D12DescriptorHeap::GatherReplayUAVResources(uint32_t first, uint32_t count,
                                                         std::set<ResourceId> &resources)
{
  if(first > numDescriptors || count > numDescriptors - first)
    return false;
  if(!m_ReplayUAVIndexReady)
  {
    UpdateReplayUAVIndex(0, numDescriptors);
    m_ReplayUAVIndexReady = true;
  }
  m_ReplayUAVDescriptors.Gather(first, count, resources);
  return true;
}

void D3D12ReplayDescriptorReferences::Add(uint32_t index, ResourceId resource)
{
  if(!m_Complete || resource == ResourceId())
    return;
  if(m_References[resource].insert(index).second && ++m_Count > 1024 * 1024)
  {
    // Bound capture metadata. Losing precision must make future proofs fail closed.
    m_Complete = false;
    m_References.clear();
  }
}

bool D3D12ReplayDescriptorReferences::MayReference(ResourceId resource, uint32_t first,
                                                 uint32_t count) const
{
  if(!m_Complete || uint64_t(first) + count > uint64_t(UINT_MAX) + 1)
    return true;
  auto found = m_References.find(resource);
  if(found == m_References.end())
    return false;
  auto index = found->second.lower_bound(first);
  return index != found->second.end() && uint64_t(*index) < uint64_t(first) + count;
}

void WrappedID3D12DescriptorHeap::RecordReplayReadReference(uint32_t index,
                                                           const D3D12Descriptor &descriptor)
{
  if(descriptor.GetType() == D3D12DescriptorType::CBV)
  {
    const auto &cbv = descriptor.GetCBV();
    if(cbv.BufferLocation)
    {
      ResourceId id;
      UINT64 offset = 0;
      WrappedID3D12Resource::GetResIDFromAddr(cbv.BufferLocation, id, offset);
      if(id == ResourceId() || !cbv.SizeInBytes)
        m_ReplayBufferReadRanges.Invalidate();
      else
        m_ReplayBufferReadRanges.Add(index, id, offset, cbv.SizeInBytes);
    }
  }
  if(descriptor.GetType() == D3D12DescriptorType::SRV ||
     descriptor.GetType() == D3D12DescriptorType::UAV)
  {
    m_ReplayReadReferences.Add(index, descriptor.GetResResourceId());
    m_ReplayBufferReadRanges.Add(index, descriptor.GetResResourceId(), 0, ~0ULL);
    if(descriptor.GetType() == D3D12DescriptorType::UAV)
    {
      m_ReplayReadReferences.Add(index, descriptor.GetCounterResourceId());
      m_ReplayBufferReadRanges.Add(index, descriptor.GetCounterResourceId(), 0, ~0ULL);
    }
  }
}

bool WrappedID3D12DescriptorHeap::PrepareReplayReadReferences()
{
  if(!m_ReplayReadReferencesReady)
  {
    // Dynamic descriptor handlers recorded every loading-time mutation above. Add the immutable
    // frame baseline and final loading contents, including slots never changed by the frame.
    const D3D12InitialContents initial =
        m_pDevice->GetResourceManager()->GetInitialContents(GetResourceID());
    if(initial.resourceType != Resource_DescriptorHeap || !initial.resource)
      return false;
    WrappedID3D12DescriptorHeap *baseline = (WrappedID3D12DescriptorHeap *)initial.resource;
    if(baseline->GetNumDescriptors() != numDescriptors)
      return false;
    for(uint32_t i = 0; i < numDescriptors; i++)
    {
      RecordReplayReadReference(i, baseline->GetDescriptors()[i]);
      RecordReplayReadReference(i, descriptors[i]);
    }
    m_ReplayReadReferencesReady = true;
  }
  return true;
}

bool WrappedID3D12DescriptorHeap::ReplayRangeMayReference(ResourceId resource, uint32_t first,
                                                          uint32_t count)
{
  if(first > numDescriptors || count > numDescriptors - first || !PrepareReplayReadReferences())
    return true;
  return m_ReplayReadReferences.MayReference(resource, first, count);
}

void D3D12ReplayBufferDescriptorRanges::Add(uint32_t slot, ResourceId resource, uint64_t offset,
                                            uint64_t size)
{
  if(!m_Complete || resource == ResourceId())
    return;
  if(!size || (size != ~0ULL && size > ~0ULL - offset))
  {
    Invalidate();
    return;
  }
  if(m_Ranges[resource][slot].insert({offset, size}).second && ++m_Count > 1024 * 1024)
    Invalidate();
}

bool D3D12ReplayBufferDescriptorRanges::Gather(ResourceId resource, uint32_t first, uint32_t count,
                                               rdcarray<rdcpair<uint64_t, uint64_t>> &ranges,
                                               size_t &work) const
{
  if(!m_Complete || uint64_t(first) + count > uint64_t(UINT_MAX) + 1 || !work)
    return false;
  work--;
  const auto found = m_Ranges.find(resource);
  if(found == m_Ranges.end())
    return true;
  for(auto slot = found->second.lower_bound(first);
      slot != found->second.end() && uint64_t(slot->first) < uint64_t(first) + count; ++slot)
    for(const auto &range : slot->second)
    {
      if(!work)
        return false;
      work--;
      ranges.push_back(range);
    }
  return true;
}

bool WrappedID3D12DescriptorHeap::GatherReplayBufferReadRanges(
    ResourceId resource, uint32_t first, uint32_t count,
    rdcarray<rdcpair<uint64_t, uint64_t>> &ranges, size_t &work)
{
  return first <= numDescriptors && count <= numDescriptors - first &&
         PrepareReplayReadReferences() &&
         m_ReplayBufferReadRanges.Gather(resource, first, count, ranges, work);
}

void WrappedID3D12DescriptorHeap::InvalidateInitialDescriptorRestore()
{
  // Called before resource/shader binding replacements can change the replay. The next reset
  // deliberately takes the complete baseline path even when no captured descriptor write ran.
  m_InitialDescriptorSource = NULL;
  m_InitialDescriptorDirty.ClearDirty();
  cachedDescriptors.Clear();
}

bool WrappedID3D12DescriptorHeap::GetCheckpointDescriptorRanges(
    ResourceId &baseline, rdcarray<D3D12DescriptorRestoreRange> &ranges)
{
  baseline = ResourceId();
  ranges.clear();
  if(!m_InitialDescriptorSource || m_RestoringInitialDescriptors || m_pDevice->HasFatalError() ||
     m_InitialDescriptorSource->GetNumDescriptors() != numDescriptors)
    return false;

  baseline = GetResID(m_InitialDescriptorSource);
  m_InitialDescriptorDirty.GetRanges(ranges);
  return true;
}

uint64_t WrappedID3D12DescriptorHeap::GetCheckpointDescriptorBytes() const
{
  // Exactly the same baseline and complete 64-slot blocks as GetCheckpointDescriptorRanges.
  // Counting is O(1), so loading can record a boundary without sorting/materialising ranges.
  if(!m_InitialDescriptorSource || m_RestoringInitialDescriptors || m_pDevice->HasFatalError() ||
     m_InitialDescriptorSource->GetNumDescriptors() != numDescriptors)
    return uint64_t(numDescriptors) * sizeof(D3D12Descriptor);
  return m_InitialDescriptorDirty.DescriptorCount() * sizeof(D3D12Descriptor);
}

void WrappedID3D12DescriptorHeap::RestoreInitialDescriptors(WrappedID3D12DescriptorHeap *source,
                                                            bool forceFullRestore)
{
  if(source == NULL || m_pDevice->HasFatalError())
    return;

  const uint32_t count = source->GetNumDescriptors();
  bool fullRestore = forceFullRestore || count <= 1024 || m_InitialDescriptorSource != source;
  rdcarray<D3D12DescriptorRestoreRange> ranges;
  if(!fullRestore)
  {
    m_InitialDescriptorDirty.GetRanges(ranges);
    // Highly fragmented heaps are cheaper to restore in one copy than thousands of tiny calls.
    fullRestore = ranges.size() > 1024;
  }
  if(fullRestore)
  {
    ranges.clear();
    if(count)
      ranges.push_back({0, count});
    AddReplayTimingCounter(ReplayTimingCounter::InitialDescriptorFullRestores);
  }

  rdcarray<D3D12DescriptorRestoreRange> deferred;
  if(count > 1024)
    m_pDevice->GetCheckpointInitialDescriptorRanges(GetResourceID(), GetResID(source), count,
                                                   ranges, deferred);

  uint64_t copied = 0;
  m_RestoringInitialDescriptors = true;
  for(const D3D12DescriptorRestoreRange &range : ranges)
  {
    // Wrapped copies update both native descriptors and RenderDoc's CPU metadata. The hook in
    // CopyDescriptorsSimple must not mark this initial-state copy as a new replay mutation.
    m_pDevice->CopyDescriptorsSimple(range.count, descriptors[range.first],
                                    source->GetDescriptors()[range.first], source->GetDesc().Type);
    copied += range.count;
  }
  m_RestoringInitialDescriptors = false;
  AddReplayTimingCounter(ReplayTimingCounter::InitialDescriptors, copied);
  AddReplayTimingCounter(ReplayTimingCounter::InitialDescriptorsSkipped, count - copied);
  AddReplayTimingCounter(ReplayTimingCounter::InitialDescriptorRanges, ranges.size());

  if(m_pDevice->HasFatalError())
  {
    InvalidateInitialDescriptorRestore();
    return;
  }

  if(fullRestore)
    m_InitialDescriptorDirty.Reset(count > 1024 ? count : 0);
  else
    m_InitialDescriptorDirty.ClearDirty();
  // Small heaps keep the simpler complete-copy path and need no dirty tracking allocation.
  m_InitialDescriptorSource = count > 1024 ? source : NULL;
  // These slots were deliberately left for the checkpoint overlay, so they are still different
  // from the immutable initial baseline even when the overlay subsequently finds equal values.
  for(const auto &range : deferred)
    m_InitialDescriptorDirty.MarkRange(range.first, range.count);
}

#if ENABLED(ENABLE_UNIT_TESTS)

#include "catch/catch.hpp"

TEST_CASE("D3D12 checkpoint descriptor overlays retain only their complete delta ranges",
          "[d3d12][replay][descriptor-restore]")
{
  rdcarray<D3D12DescriptorRestoreRange> copies = {{0, 130}}, excluded = {{64, 64}}, result;
  REQUIRE(D3D12SubtractDescriptorRanges(130, copies, excluded, result));
  REQUIRE(result.size() == 2);
  CHECK(result[0].first == 0);
  CHECK(result[0].count == 64);
  CHECK(result[1].first == 128);
  CHECK(result[1].count == 2);
  // Current dirty ranges may begin inside a saved block or end before the next saved block.
  copies = {{16, 64}, {100, 30}};
  excluded = {{0, 64}, {128, 2}};
  REQUIRE(D3D12SubtractDescriptorRanges(130, copies, excluded, result));
  REQUIRE(result.size() == 2);
  CHECK(result[0].first == 64);
  CHECK(result[0].count == 16);
  CHECK(result[1].first == 100);
  CHECK(result[1].count == 28);
  excluded = {{0, 130}};
  REQUIRE(D3D12SubtractDescriptorRanges(130, copies, excluded, result));
  CHECK(result.empty());
  excluded = {{128, 3}};
  CHECK_FALSE(D3D12SubtractDescriptorRanges(130, copies, excluded, result));
  REQUIRE(result.size() == copies.size());
  CHECK(result[0].first == copies[0].first);
  CHECK(result[0].count == copies[0].count);
  CHECK_FALSE(D3D12SubtractDescriptorRanges(130, copies, {{64, 64}, {32, 32}}, result));
  CHECK_FALSE(D3D12SubtractDescriptorRanges(130, copies, {{0, 0}}, result));
  CHECK_FALSE(D3D12SubtractDescriptorRanges(~0U, copies, {{~0U - 1, 4}}, result));
}

TEST_CASE("D3D12 descriptor read proof preserves every captured slot identity",
          "[d3d12][replay][clear-prefix]")
{
  D3D12ReplayDescriptorReferences references;
  const ResourceId before = ResourceIDGen::GetNewUniqueID();
  const ResourceId after = ResourceIDGen::GetNewUniqueID();
  references.Add(17, before);
  references.Add(17, after);    // descriptor changed between recording and submission
  references.Add(3000, before);
  CHECK(references.Complete());
  CHECK(references.MayReference(before, 16, 2));
  CHECK(references.MayReference(after, 16, 2));
  CHECK_FALSE(references.MayReference(before, 18, 10));
  CHECK_FALSE(references.MayReference(after, 3000, 1));
  CHECK(references.MayReference(before, 3000, 1));
  CHECK_FALSE(references.MayReference(before, 17, 0));
  CHECK(references.MayReference(before, ~0U, 2));
  references.Add(17, before);    // duplicate writes must not remove the older identity
  CHECK(references.MayReference(after, 17, 1));
}

TEST_CASE("D3D12 descriptor buffer bounds retain old views and fail closed on missing evidence",
          "[d3d12][replay][bufferpatch]")
{
  D3D12ReplayBufferDescriptorRanges index;
  const ResourceId buffer = ResourceIDGen::GetNewUniqueID();
  const ResourceId other = ResourceIDGen::GetNewUniqueID();
  index.Add(3, buffer, 256, 256);
  index.Add(3, buffer, 768, 256);
  index.Add(4, other, 0, ~0ULL);
  index.Add(5, buffer, 512, 256);
  rdcarray<rdcpair<uint64_t, uint64_t>> ranges;
  size_t work = 100;
  REQUIRE(index.Gather(buffer, 3, 1, ranges, work));
  REQUIRE(ranges.size() == 2);
  CHECK(ranges[0].first == 256);
  CHECK(ranges[0].second == 256);
  CHECK(ranges[1].first == 768);
  CHECK(ranges[1].second == 256);
  ranges.clear();
  REQUIRE(index.Gather(buffer, 4, 1, ranges, work));
  CHECK(ranges.empty());
  REQUIRE(index.Gather(buffer, 5, 1, ranges, work));
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 512);
  work = 1;
  CHECK_FALSE(index.Gather(buffer, 3, 1, ranges, work));
  work = 100;
  CHECK_FALSE(index.Gather(buffer, ~0U, 2, ranges, work));
  index.Add(6, buffer, ~0ULL - 4, 8);
  CHECK_FALSE(index.Gather(other, 4, 1, ranges, work));
}

TEST_CASE("D3D12 submitted UAV ranges include counters and follow descriptor overwrites",
          "[d3d12][replay][dirty-restore]")
{
  D3D12ReplayUAVIndex index;
  const ResourceId first = ResourceIDGen::GetNewUniqueID();
  const ResourceId counter = ResourceIDGen::GetNewUniqueID();
  const ResourceId replacement = ResourceIDGen::GetNewUniqueID();
  index.Set(5, first, ResourceId());
  index.Set(1000001, first, counter);
  index.Set(2000000, replacement, ResourceId());
  std::set<ResourceId> writes;
  index.Gather(1000, 1500000, writes);
  CHECK(writes.size() == 2);
  CHECK(writes.count(first) == 1);
  CHECK(writes.count(counter) == 1);
  CHECK(writes.count(replacement) == 0);

  // A CopyDescriptors/native Create can replace the same location between two submissions.
  index.EraseRange(1000000, 64);
  index.Set(1000001, replacement, ResourceId());
  writes.clear();
  index.Gather(1000001, 1, writes);
  CHECK(writes.size() == 1);
  CHECK(writes.count(replacement) == 1);
  CHECK(writes.count(counter) == 0);

  // Restoring that block to a non-UAV baseline removes the preceding destination/counter.
  index.EraseRange(1000000, 64);
  writes.clear();
  index.Gather(1000001, 1, writes);
  CHECK(writes.empty());
  index.Set(UINT_MAX, counter, ResourceId());
  index.EraseRange(UINT_MAX, 1);
  index.Gather(UINT_MAX, 1, writes);
  CHECK(writes.empty());
  index.Gather(0, 6, writes);
  CHECK(writes.count(first) == 1);
}

TEST_CASE("D3D12 descriptor restore coalesces dirty blocks and clamps the heap tail",
          "[d3d12][replay][descriptor-restore]")
{
  D3D12DescriptorRestoreTracker tracker;
  rdcarray<D3D12DescriptorRestoreRange> ranges;
  tracker.Reset(130);
  CHECK(tracker.DescriptorCount() == 0);
  tracker.GetRanges(ranges);
  CHECK(ranges.empty());

  tracker.MarkRange(63, 2);
  tracker.MarkRange(63, 2);
  tracker.GetRanges(ranges);
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 0);
  CHECK(ranges[0].count == 128);
  CHECK(tracker.DescriptorCount() == 128);

  tracker.MarkRange(128, ~0U);
  tracker.GetRanges(ranges);
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 0);
  CHECK(ranges[0].count == 130);
  CHECK(tracker.DescriptorCount() == 130);

  tracker.ClearDirty();
  CHECK(tracker.DescriptorCount() == 0);
  tracker.MarkRange(129, 1);
  tracker.GetRanges(ranges);
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 128);
  CHECK(ranges[0].count == 2);
  CHECK(tracker.DescriptorCount() == 2);
}

TEST_CASE("D3D12 descriptor restore tracks sparse writes across mask words",
          "[d3d12][replay][descriptor-restore]")
{
  D3D12DescriptorRestoreTracker tracker;
  rdcarray<D3D12DescriptorRestoreRange> ranges;
  tracker.Reset(8193);
  tracker.MarkRange(8192, 1);
  tracker.MarkRange(0, 1);
  tracker.MarkRange(4096, 1);
  tracker.MarkRange(8193, 100);
  tracker.MarkRange(100, 0);
  tracker.GetRanges(ranges);
  REQUIRE(ranges.size() == 3);
  CHECK(ranges[0].first == 0);
  CHECK(ranges[0].count == 64);
  CHECK(ranges[1].first == 4096);
  CHECK(ranges[1].count == 64);
  CHECK(ranges[2].first == 8192);
  CHECK(ranges[2].count == 1);
  CHECK(tracker.DescriptorCount() == 129);

  tracker.ClearDirty();
  tracker.MarkRange(4096, 1);
  tracker.GetRanges(ranges);
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 4096);
  CHECK(tracker.DescriptorCount() == 64);

  tracker.Reset(0);
  tracker.MarkRange(0, ~0U);
  tracker.GetRanges(ranges);
  CHECK(ranges.empty());
  CHECK(tracker.DescriptorCount() == 0);
}

TEST_CASE("D3D12 descriptor boundary counts remain equal to the complete saved blocks",
          "[d3d12][replay][checkpoints][descriptor-restore]")
{
  D3D12DescriptorRestoreTracker tracker;
  rdcarray<D3D12DescriptorRestoreRange> ranges;
  tracker.Reset(1000003);
  for(uint32_t i = 0; i < 4096; ++i)
  {
    // Repeated/overlapping writes, sparse blocks, and a partial final block are all counted
    // exactly once; boundary observation itself must not mutate the subsequent dirty set.
    tracker.MarkRange((i * 977) % 1000003, i % 131);
    if(i % 61 == 0)
    {
      tracker.GetRanges(ranges);
      uint64_t count = 0;
      for(const auto &range : ranges)
        count += range.count;
      CHECK(tracker.DescriptorCount() == count);
    }
  }
  tracker.MarkRange(1000002, ~0U);
  tracker.GetRanges(ranges);
  uint64_t count = 0;
  for(const auto &range : ranges)
    count += range.count;
  CHECK(tracker.DescriptorCount() == count);
  tracker.ClearDirty();
  CHECK(tracker.DescriptorCount() == 0);
}

TEST_CASE("D3D12 inspector descriptor cache is sparse and bounded across scans",
          "[d3d12][descriptor-view-cache]")
{
  D3D12DescriptorViewCache cache;
  const uint32_t count = 1000003;
  Descriptor view;
  view.type = DescriptorType::ConstantBuffer;
  view.resource = ResourceIDGen::GetNewUniqueID();
  view.byteOffset = 256;
  view.byteSize = 256;
  CHECK(cache.Find(0) == NULL);
  CHECK(cache.AllocatedBytes() == 0);
  cache.Store(count - 1, count, view);
  REQUIRE(cache.Find(count - 1) != NULL);
  CHECK(bool(*cache.Find(count - 1) == view));
  CHECK(cache.ResidentPages() == 1);
  CHECK(cache.AllocatedBytes() < 128 * 1024);
  cache.Store(count, count, view);
  REQUIRE(cache.Find(count) !=
          NULL);    // same allocated tail page, but the rejected store wrote nothing
  CHECK(cache.Find(count)->type == DescriptorType::Unknown);
  cache.Clear();
  CHECK(cache.AllocatedBytes() == 0);

  for(uint32_t i = 0; i < D3D12DescriptorViewCache::MaxPages; i++)
  {
    view.byteOffset = i * 256;
    cache.Store(i * D3D12DescriptorViewCache::PageSize, count, view);
  }
  REQUIRE(cache.Find(0) != NULL);    // keep the oldest page hot
  view.byteOffset = 999;
  const uint32_t next = D3D12DescriptorViewCache::MaxPages * D3D12DescriptorViewCache::PageSize;
  cache.Store(next, count, view);
  CHECK(cache.Find(0) != NULL);
  CHECK(cache.Find(D3D12DescriptorViewCache::PageSize) == NULL);
  REQUIRE(cache.Find(next) != NULL);
  CHECK(bool(*cache.Find(next) == view));
  CHECK(cache.Find(next + 1)->type == DescriptorType::Unknown);
  CHECK(cache.ResidentPages() == D3D12DescriptorViewCache::MaxPages);

  for(uint32_t i = next; i < count; i += D3D12DescriptorViewCache::PageSize)
  {
    view.byteOffset = i;
    cache.Store(i, count, view);
    REQUIRE(cache.Find(i) != NULL);
    CHECK(bool(*cache.Find(i) == view));
    REQUIRE(cache.ResidentPages() <= D3D12DescriptorViewCache::MaxPages);
  }
  CHECK(cache.AllocatedBytes() < 3 * 1024 * 1024);
  cache.Clear();
  CHECK(cache.AllocatedBytes() == 0);
  CHECK(cache.Find(next) == NULL);
  view.resource = ResourceIDGen::GetNewUniqueID();
  cache.Store(next, count, view);
  REQUIRE(cache.Find(next) != NULL);
  CHECK(bool(*cache.Find(next) == view));    // invalidation never resurrects the old view
}

#endif    // ENABLED(ENABLE_UNIT_TESTS)

const Descriptor *D3D12DescriptorViewCache::Find(uint32_t index)
{
  const uint32_t pageIndex = index / PageSize;
  if(pageIndex >= m_Pages.size() || !m_Pages[pageIndex].views)
    return NULL;
  Page &page = m_Pages[pageIndex];
  page.lastUse = ++m_Clock;
  return &page.views[index % PageSize];
}

void D3D12DescriptorViewCache::Store(uint32_t index, uint32_t descriptorCount, const Descriptor &view)
{
  if(index >= descriptorCount)
    return;
  const uint32_t pageCount = uint32_t((uint64_t(descriptorCount) + PageSize - 1) / PageSize);
  if(m_Pages.size() < pageCount)
    m_Pages.resize(pageCount);
  const uint32_t pageIndex = index / PageSize;
  Page &page = m_Pages[pageIndex];
  if(!page.views)
  {
    if(m_Resident.size() >= MaxPages)
    {
      // Inspect only resident pages, never scan the entire captured heap on eviction.
      size_t oldest = 0;
      for(size_t i = 1; i < m_Resident.size(); i++)
        if(m_Pages[m_Resident[i]].lastUse < m_Pages[m_Resident[oldest]].lastUse)
          oldest = i;
      Page &victim = m_Pages[m_Resident[oldest]];
      page.views = victim.views;
      victim.views = NULL;
      victim.lastUse = 0;
      m_Resident[oldest] = pageIndex;
    }
    else
    {
      page.views = new Descriptor[PageSize];
      m_Resident.push_back(pageIndex);
    }
    RDCEraseMem(page.views, sizeof(Descriptor) * PageSize);
  }
  page.lastUse = ++m_Clock;
  page.views[index % PageSize] = view;
}

void D3D12DescriptorViewCache::Clear()
{
  for(uint32_t page : m_Resident)
    SAFE_DELETE_ARRAY(m_Pages[page].views);
  rdcarray<uint32_t>().swap(m_Resident);
  rdcarray<Page>().swap(m_Pages);
  m_Clock = 0;
}

bool WrappedID3D12DescriptorHeap::HasValidDescriptorCache(uint32_t index)
{
  if(!mutableDescriptorBitmask)
    return false;

  // don't cache mutable views. In theory we could but we'd need to know which ones were modified
  // mid-frame, to mark the cache as stale when initial contents are re-applied. This optimisation
  // is aimed at the assumption of a huge number of descriptors that don't change so we just don't
  // cache ones that change mid-frame
  if((mutableDescriptorBitmask[index / 64] & (1ULL << (index % 64))) != 0)
    return false;

  // anything that's not mutable is valid once it's been set at least once. Since we
  // zero-initialise, we use bind as a flag (it isn't retrieved from the cache since it depends on
  // the binding)
  const Descriptor *cached = cachedDescriptors.Find(index);
  return cached && cached->type != DescriptorType::Unknown;
}

void WrappedID3D12DescriptorHeap::GetFromDescriptorCache(uint32_t index, Descriptor &view)
{
  if(!mutableDescriptorBitmask)
    return;

  if(const Descriptor *cached = cachedDescriptors.Find(index))
    view = *cached;
}

void WrappedID3D12DescriptorHeap::SetToDescriptorCache(uint32_t index, const Descriptor &view)
{
  // HasValidDescriptorCache always rejects these entries. Do not allocate a
  // page for values that can never satisfy a later cache lookup.
  if(!mutableDescriptorBitmask || view.type == DescriptorType::Unknown ||
     (mutableDescriptorBitmask[index / 64] & (1ULL << (index % 64))) != 0)
    return;

  cachedDescriptors.Store(index, numDescriptors, view);
}

WrappedID3D12DescriptorHeap::WrappedID3D12DescriptorHeap(ResourceId id, ID3D12DescriptorHeap *real,
                                                         WrappedID3D12Device *device,
                                                         const D3D12_DESCRIPTOR_HEAP_DESC &desc,
                                                         UINT UnpatchedNumDescriptors)
    : WrappedDeviceChild12(id, real, device)
{
  realCPUBase = real->GetCPUDescriptorHandleForHeapStart();
  if(desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)
    realGPUBase = real->GetGPUDescriptorHandleForHeapStart();

  increment = device->GetUnwrappedDescriptorIncrement(desc.Type);
  numDescriptors = UnpatchedNumDescriptors;

  descriptors = new D3D12Descriptor[desc.NumDescriptors];

  m_OriginalWrappedGPUBase = (uint64_t)descriptors;

  RDCEraseMem(descriptors, sizeof(D3D12Descriptor) * desc.NumDescriptors);
  for(UINT i = 0; i < desc.NumDescriptors; i++)
    descriptors[i].Setup(this, i);

  // only cache views for "large" descriptor heaps where we expect few will actually change
  // mid-frame
  if(IsReplayMode(device->GetState()) && desc.NumDescriptors > 1024)
  {
    size_t bitmaskSize = AlignUp(desc.NumDescriptors, 64U) / 64;

    mutableDescriptorBitmask = new uint64_t[bitmaskSize];
    RDCEraseMem(mutableDescriptorBitmask, sizeof(uint64_t) * bitmaskSize);
  }
  else
  {
    mutableDescriptorBitmask = NULL;
  }
}

WrappedID3D12DescriptorHeap::~WrappedID3D12DescriptorHeap()
{
  Shutdown();
  SAFE_DELETE_ARRAY(descriptors);
  SAFE_DELETE_ARRAY(mutableDescriptorBitmask);
}

void WrappedID3D12PipelineState::ShaderEntry::BuildReflection()
{
  RDCCOMPILE_ASSERT(
      D3Dx_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT == D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT,
      "Mismatched vertex input count");

  ShaderEntryPoint entry;
  const rdcarray<ShaderEntryPoint> entries = m_DXBCFile->GetEntryPoints();
  if(entries.size() == 1)
    entry = entries[0];

  MakeShaderReflection(m_DXBCFile, entry, m_Details);
  m_Details->resourceId = GetResourceID();
}

void WrappedID3D12PipelineState::ShaderEntry::ReloadShaderDebugInformation()
{
  for(auto it = m_Shaders.begin(); it != m_Shaders.end(); ++it)
  {
    ShaderEntry *shad = it->second;
    if(ResourceIDGen::IsReplayOnlyID(shad->GetResourceID()))
      continue;
    shad->Reload();
  }
}

void WrappedID3D12PipelineState::ShaderEntry::Reload()
{
  m_Built = false;
  *m_Details = ShaderReflection();
  SAFE_DELETE(m_DXBCFile);
}

rdcpair<uint32_t, uint32_t> FindMatchingRootParameter(const D3D12RootSignature &sig,
                                                      D3D12_SHADER_VISIBILITY visibility,
                                                      D3D12_DESCRIPTOR_RANGE_TYPE rangeType,
                                                      uint32_t space, uint32_t bind)
{
  // search the root signature to find the matching entry and figure out the offset from the root binding
  for(uint32_t root = 0; root < sig.Parameters.size(); root++)
  {
    const D3D12RootSignatureParameter &param = sig.Parameters[root];

    if(param.ShaderVisibility != visibility && param.ShaderVisibility != D3D12_SHADER_VISIBILITY_ALL)
      continue;

    // identify root parameters
    if((
           // root constants
           (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS &&
            rangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV) ||
           // root CBV
           (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV &&
            rangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV) ||
           // root SRV
           (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_SRV &&
            rangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV) ||
           // root UAV
           (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_UAV &&
            rangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV)) &&
       // and matching space/binding
       param.Descriptor.RegisterSpace == space && param.Descriptor.ShaderRegister == bind)
    {
      // offset is unused since it's just the root parameter, so we indicate that with the offset
      return {root, ~0U};
    }

    uint32_t descOffset = 0;
    for(const D3D12_DESCRIPTOR_RANGE1 &range : param.ranges)
    {
      uint32_t rangeOffset = range.OffsetInDescriptorsFromTableStart;
      if(range.OffsetInDescriptorsFromTableStart == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND)
        rangeOffset = descOffset;

      if(range.RangeType == rangeType && range.RegisterSpace == space &&
         range.BaseShaderRegister <= bind &&
         (range.NumDescriptors == ~0U || bind < range.BaseShaderRegister + range.NumDescriptors))
      {
        return {root, rangeOffset + (bind - range.BaseShaderRegister)};
      }

      descOffset = rangeOffset + range.NumDescriptors;
    }
  }

  // if not found above, and looking for samplers, look at static samplers next
  if(rangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER)
  {
    // indicate that we're looking up static samplers
    uint32_t numRoots = (uint32_t)sig.Parameters.size();
    for(uint32_t samp = 0; samp < sig.StaticSamplers.size(); samp++)
    {
      if(sig.StaticSamplers[samp].RegisterSpace == space &&
         sig.StaticSamplers[samp].ShaderRegister == bind)
      {
        return {numRoots, samp};
      }
    }
  }

  return {~0U, 0};
}

void WrappedID3D12PipelineState::FetchRootSig(D3D12ShaderCache *shaderCache)
{
  if(compute)
  {
    if(compute->GetRootSigBlob().SerializedBlobSizeInBytes > 0)
    {
      usedSig = DecodeRootSig(compute->GetRootSigBlob().pSerializedBlob,
                              compute->GetRootSigBlob().SerializedBlobSizeInBytes);
    }
    else if(compute->GetRootSigIfPresent())
    {
      usedSig = ((WrappedID3D12RootSignature *)compute->GetRootSigIfPresent())->sig;
    }
    else
    {
      D3D12_SHADER_BYTECODE desc = CS()->GetDesc();
      if(DXBC::DXBCContainer::CheckForRootSig(desc.pShaderBytecode, desc.BytecodeLength))
      {
        usedSig = DecodeRootSig(desc.pShaderBytecode, desc.BytecodeLength);
      }
      else
      {
        RDCWARN("Couldn't find root signature in either desc or compute shader");
      }
    }
  }
  else if(graphics)
  {
    if(graphics->GetRootSigBlob().SerializedBlobSizeInBytes > 0)
    {
      usedSig = DecodeRootSig(graphics->GetRootSigBlob().pSerializedBlob,
                              graphics->GetRootSigBlob().SerializedBlobSizeInBytes);
    }
    else if(graphics->GetRootSigIfPresent())
    {
      usedSig = ((WrappedID3D12RootSignature *)graphics->GetRootSigIfPresent())->sig;
    }
    else
    {
      // if there is any root signature it must match in all shaders, so we just have to find the first one.
      for(ShaderEntry *shad : {PS(), VS(), HS(), DS(), GS(), AS(), MS()})
      {
        if(shad)
        {
          D3D12_SHADER_BYTECODE desc = shad->GetDesc();

          if(DXBC::DXBCContainer::CheckForRootSig(desc.pShaderBytecode, desc.BytecodeLength))
          {
            usedSig = DecodeRootSig(desc.pShaderBytecode, desc.BytecodeLength);
            return;
          }
        }
      }

      RDCWARN("Couldn't find root signature in either desc or any bound shader");
    }
  }
}

void WrappedID3D12PipelineState::ProcessDescriptorAccess()
{
  if(m_AccessProcessed)
    return;
  m_AccessProcessed = true;

  for(ShaderEntry *shad : {VS(), HS(), DS(), GS(), PS(), AS(), MS(), CS()})
  {
    if(!shad)
      continue;

    const ShaderReflection &refl = shad->GetDetails();

    D3D12_SHADER_VISIBILITY visibility;
    switch(refl.stage)
    {
      case ShaderStage::Vertex: visibility = D3D12_SHADER_VISIBILITY_VERTEX; break;
      case ShaderStage::Hull: visibility = D3D12_SHADER_VISIBILITY_HULL; break;
      case ShaderStage::Domain: visibility = D3D12_SHADER_VISIBILITY_DOMAIN; break;
      case ShaderStage::Geometry: visibility = D3D12_SHADER_VISIBILITY_GEOMETRY; break;
      case ShaderStage::Pixel: visibility = D3D12_SHADER_VISIBILITY_PIXEL; break;
      case ShaderStage::Amplification: visibility = D3D12_SHADER_VISIBILITY_AMPLIFICATION; break;
      case ShaderStage::Mesh: visibility = D3D12_SHADER_VISIBILITY_MESH; break;
      default: visibility = D3D12_SHADER_VISIBILITY_ALL; break;
    }

    DescriptorAccess access;
    access.stage = refl.stage;

    // we will store the root signature element in byteSize to be decoded into descriptorStore later
    access.byteSize = 0;

    staticDescriptorAccess.reserve(staticDescriptorAccess.size() + refl.constantBlocks.size() +
                                   refl.samplers.size() + refl.readOnlyResources.size() +
                                   refl.readWriteResources.size());

    RDCASSERT(refl.constantBlocks.size() < 0xffff, refl.constantBlocks.size());
    for(uint16_t i = 0; i < refl.constantBlocks.size(); i++)
    {
      const ConstantBlock &bind = refl.constantBlocks[i];

      // arrayed descriptors will be handled with bindless feedback
      if(bind.bindArraySize > 1)
        continue;

      access.type = DescriptorType::ConstantBuffer;
      access.index = i;
      rdctie(access.byteSize, access.byteOffset) =
          FindMatchingRootParameter(usedSig, visibility, D3D12_DESCRIPTOR_RANGE_TYPE_CBV,
                                    bind.fixedBindSetOrSpace, bind.fixedBindNumber);

      if(access.byteSize != ~0U)
        staticDescriptorAccess.push_back(access);
    }

    RDCASSERT(refl.samplers.size() < 0xffff, refl.samplers.size());
    for(uint16_t i = 0; i < refl.samplers.size(); i++)
    {
      const ShaderSampler &bind = refl.samplers[i];

      // arrayed descriptors will be handled with bindless feedback
      if(bind.bindArraySize > 1)
        continue;

      access.type = DescriptorType::Sampler;
      access.index = i;
      rdctie(access.byteSize, access.byteOffset) =
          FindMatchingRootParameter(usedSig, visibility, D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,
                                    bind.fixedBindSetOrSpace, bind.fixedBindNumber);

      if(access.byteSize != ~0U)
        staticDescriptorAccess.push_back(access);
    }

    RDCASSERT(refl.readOnlyResources.size() < 0xffff, refl.readOnlyResources.size());
    for(uint16_t i = 0; i < refl.readOnlyResources.size(); i++)
    {
      const ShaderResource &bind = refl.readOnlyResources[i];

      // arrayed descriptors will be handled with bindless feedback
      if(bind.bindArraySize > 1)
        continue;

      access.type = refl.readOnlyResources[i].descriptorType;
      access.index = i;
      rdctie(access.byteSize, access.byteOffset) =
          FindMatchingRootParameter(usedSig, visibility, D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
                                    bind.fixedBindSetOrSpace, bind.fixedBindNumber);

      if(access.byteSize != ~0U)
        staticDescriptorAccess.push_back(access);
    }

    RDCASSERT(refl.readWriteResources.size() < 0xffff, refl.readWriteResources.size());
    for(uint16_t i = 0; i < refl.readWriteResources.size(); i++)
    {
      const ShaderResource &bind = refl.readWriteResources[i];

      // arrayed descriptors will be handled with bindless feedback
      if(bind.bindArraySize > 1)
        continue;

      access.type = refl.readWriteResources[i].descriptorType;
      access.index = i;
      rdctie(access.byteSize, access.byteOffset) =
          FindMatchingRootParameter(usedSig, visibility, D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                                    bind.fixedBindSetOrSpace, bind.fixedBindNumber);

      if(access.byteSize != ~0U)
        staticDescriptorAccess.push_back(access);
    }
  }
}

D3D12ShaderExportDatabase::D3D12ShaderExportDatabase(ResourceId id, D3D12RTManager *rayManager)
    : RefCounter12(NULL), objectId(id), m_RayManager(rayManager)
{
  m_RayManager->RegisterExportDatabase(this);
}

D3D12ShaderExportDatabase::~D3D12ShaderExportDatabase()
{
  for(D3D12ShaderExportDatabase *parent : parents)
  {
    SAFE_RELEASE(parent);
  }

  m_RayManager->UnregisterExportDatabase(this);
}

void D3D12ShaderExportDatabase::PopulateDatabase(size_t NumSubobjects,
                                                 const D3D12_STATE_SUBOBJECT *subobjects)
{
  // store the default local root signature - if we only find one in the whole state object then it becomes default
  uint32_t defaultRoot = ~0U;
  bool unassocDefaultValid = false;
  bool explicitDefault = false;
  bool unassocDXILDefaultValid = false;
  bool explicitDXILDefault = false;
  uint32_t dxilDefaultRoot = ~0U;

  rdcarray<rdcpair<rdcstr, uint32_t>> explicitRootSigAssocs;
  rdcarray<rdcstr> explicitDefaultDxilAssocs;
  rdcarray<rdcpair<rdcstr, rdcstr>> explicitDxilAssocs;
  rdcflatmap<rdcstr, uint32_t> dxilLocalRootSigs;

  rdcarray<rdcpair<rdcstr, uint32_t>> inheritedRootSigAssocs;
  rdcarray<rdcpair<rdcstr, rdcstr>> inheritedDXILRootSigAssocs;
  rdcflatmap<rdcstr, uint32_t> inheritedDXILLocalRootSigs;

  // fill shader exports list as well as local root signature lookups.
  // shader exports that can be queried come from two sources:
  // - hit groups
  // - exports from a DXIL library
  // - exports from a collection
  for(size_t i = 0; i < NumSubobjects; i++)
  {
    if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP)
    {
      D3D12_HIT_GROUP_DESC *desc = (D3D12_HIT_GROUP_DESC *)subobjects[i].pDesc;
      AddExport(StringFormat::Wide2UTF8(desc->HitGroupExport));

      rdcarray<rdcstr> shaders;
      if(desc->IntersectionShaderImport)
        shaders.push_back(StringFormat::Wide2UTF8(desc->IntersectionShaderImport));
      if(desc->AnyHitShaderImport)
        shaders.push_back(StringFormat::Wide2UTF8(desc->AnyHitShaderImport));
      if(desc->ClosestHitShaderImport)
        shaders.push_back(StringFormat::Wide2UTF8(desc->ClosestHitShaderImport));

      // register the hit group so that if we get associations with the individual shaders we
      // can apply that up to the hit group
      AddLastHitGroupShaders(std::move(shaders));
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY)
    {
      D3D12_DXIL_LIBRARY_DESC *dxil = (D3D12_DXIL_LIBRARY_DESC *)subobjects[i].pDesc;

      size_t rdatSize = 0;
      const byte *rdatData = DXBC::DXBCContainer::FindChunk(
          (const byte *)dxil->DXILLibrary.pShaderBytecode, dxil->DXILLibrary.BytecodeLength,
          DXBC::FOURCC_RDAT, rdatSize);
      DXIL::RDATData rdat;
      bool haveRDAT = DXBC::DXBCContainer::GetRuntimeData(rdatData, rdatSize, rdat);

      rdcarray<rdcstr> exports;
      if(dxil->NumExports > 0)
      {
        for(UINT e = 0; e < dxil->NumExports; e++)
        {
          // Name is always the name used for exports - if renaming then the renamed-from name
          // is only used to lookup in the dxil library and not for any associations-by-name
          AddExport(StringFormat::Wide2UTF8(dxil->pExports[e].Name));
          exports.push_back(StringFormat::Wide2UTF8(dxil->pExports[e].Name));
        }
      }
      else
      {
        // hard part, we need to parse the DXIL to get the entry points
        rdcarray<ShaderEntryPoint> entries;

        if(haveRDAT)
        {
          entries = rdat.GetEntryPoints();
        }
        else
        {
          RDCERR("Falling back to expensive container-based enumeration of entry points");

          DXBC::DXBCContainer container(
              bytebuf((byte *)dxil->DXILLibrary.pShaderBytecode, dxil->DXILLibrary.BytecodeLength),
              rdcstr(), GraphicsAPI::D3D12, ~0U, ~0U);

          entries = container.GetEntryPoints();
        }

        for(const ShaderEntryPoint &e : entries)
          AddExport(e.name);
      }

      // import local root signature subobjects
      rdcarray<rdcstr> localRSs;
      if(haveRDAT)
      {
        for(const DXIL::RDATData::SubobjectInfo &sub : rdat.subobjectsInfo)
        {
          if(sub.type == DXIL::RDATData::SubobjectInfo::SubobjectType::Hitgroup)
          {
            if(dxil->NumExports == 0)
              AddExport(sub.name);
          }
          else if(sub.type == DXIL::RDATData::SubobjectInfo::SubobjectType::LocalRS)
          {
            if(exports.contains(sub.name) || exports.empty())
            {
              localRSs.push_back(sub.name);
              uint32_t rsIndex = m_RayManager->RegisterLocalRootSig(
                  DecodeRootSig(sub.rs.data.data(), sub.rs.data.size(), false));

              // ignore these if an explicit default association has been made
              if(!explicitDXILDefault)
              {
                // if multiple root signatures are defined, then there can't be an unspecified default
                unassocDXILDefaultValid = dxilLocalRootSigs.empty();
                dxilDefaultRoot = rsIndex;
              }

              dxilLocalRootSigs[sub.name] = rsIndex;
            }
          }
          else if(sub.type == DXIL::RDATData::SubobjectInfo::SubobjectType::SubobjectToExportsAssoc)
          {
            // only care about local RS associations
            if(localRSs.contains(sub.assoc.subobject))
            {
              if(sub.assoc.exports.empty())
              {
                explicitDXILDefault = true;
                // TODO do we need a different level of priority for this vs an explicit default in code?
                explicitDefaultDxilAssocs.push_back(sub.assoc.subobject);
              }
            }
          }
        }
      }
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_EXISTING_COLLECTION)
    {
      D3D12_EXISTING_COLLECTION_DESC *coll = (D3D12_EXISTING_COLLECTION_DESC *)subobjects[i].pDesc;

      WrappedID3D12StateObject *stateObj = (WrappedID3D12StateObject *)coll->pExistingCollection;

      if(coll->NumExports > 0)
      {
        for(UINT e = 0; e < coll->NumExports; e++)
          InheritCollectionExport(stateObj->exports, StringFormat::Wide2UTF8(coll->pExports[e].Name),
                                  StringFormat::Wide2UTF8(coll->pExports[e].ExportToRename
                                                              ? coll->pExports[e].ExportToRename
                                                              : coll->pExports[e].Name));
      }
      else
      {
        InheritAllCollectionExports(stateObj->exports);
      }

      // inherit explicit associations from the collection as lowest priority
      inheritedRootSigAssocs.append(stateObj->exports->danglingRootSigAssocs);
      inheritedDXILRootSigAssocs.append(stateObj->exports->danglingDXILRootSigAssocs);

      for(auto it = stateObj->exports->danglingDXILLocalRootSigs.begin();
          it != stateObj->exports->danglingDXILLocalRootSigs.end(); ++it)
      {
        // don't override any local root signatures with the same name we already have. Not sure
        // how this conflict should be resolved properly?
        if(dxilLocalRootSigs.find(it->first) == dxilLocalRootSigs.end())
          dxilLocalRootSigs[it->first] = it->second;
      }
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE)
    {
      // ignore these if an explicit default association has been made
      if(!explicitDefault)
      {
        // if multiple root signatures are defined, then there can't be an unspecified default
        unassocDefaultValid = (defaultRoot == ~0U);
        WrappedID3D12RootSignature *wrappedRoot =
            (WrappedID3D12RootSignature *)((D3D12_LOCAL_ROOT_SIGNATURE *)subobjects[i].pDesc)
                ->pLocalRootSignature;

        defaultRoot = wrappedRoot->localRootSigIdx;
      }
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_SERIALIZED_ROOT_SIGNATURE)
    {
      // ignore these if an explicit default association has been made
      if(!explicitDefault)
      {
        // if multiple root signatures are defined, then there can't be an unspecified default
        unassocDefaultValid = (defaultRoot == ~0U);
        D3D12_SERIALIZED_ROOT_SIGNATURE_DESC &RootDesc =
            ((D3D12_LOCAL_SERIALIZED_ROOT_SIGNATURE *)subobjects[i].pDesc)->Desc;
        defaultRoot = m_RayManager->RegisterLocalRootSig(
            DecodeRootSig(RootDesc.pSerializedBlob, RootDesc.SerializedBlobSizeInBytes));
      }
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION)
    {
      D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION *assoc =
          (D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION *)subobjects[i].pDesc;

      const D3D12_STATE_SUBOBJECT *other = assoc->pSubobjectToAssociate;

      // only care about associating local root signatures
      if(other->Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE ||
         other->Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_SERIALIZED_ROOT_SIGNATURE)
      {
        uint32_t localRSIdx = ~0U;

        if(other->Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE)
        {
          ID3D12RootSignature *root =
              ((D3D12_LOCAL_ROOT_SIGNATURE *)other->pDesc)->pLocalRootSignature;

          WrappedID3D12RootSignature *wrappedRoot = (WrappedID3D12RootSignature *)root;
          localRSIdx = wrappedRoot->localRootSigIdx;
        }
        else if(other->Type == D3D12_STATE_SUBOBJECT_TYPE_LOCAL_SERIALIZED_ROOT_SIGNATURE)
        {
          D3D12_SERIALIZED_ROOT_SIGNATURE_DESC &RootDesc =
              ((D3D12_LOCAL_SERIALIZED_ROOT_SIGNATURE *)other->pDesc)->Desc;
          localRSIdx = m_RayManager->RegisterLocalRootSig(
              DecodeRootSig(RootDesc.pSerializedBlob, RootDesc.SerializedBlobSizeInBytes));
        }

        // if there are no exports this is an explicit default association. We assume this
        // matches and doesn't conflict
        if(assoc->NumExports == NULL)
        {
          explicitDefault = true;
          defaultRoot = localRSIdx;
        }
        else
        {
          // otherwise record the explicit associations - these may refer to exports that
          // haven't been seen yet so we record them locally
          for(UINT e = 0; e < assoc->NumExports; e++)
            explicitRootSigAssocs.push_back({StringFormat::Wide2UTF8(assoc->pExports[e]), localRSIdx});
        }
      }
    }
    else if(subobjects[i].Type == D3D12_STATE_SUBOBJECT_TYPE_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION)
    {
      D3D12_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION *assoc =
          (D3D12_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION *)subobjects[i].pDesc;

      rdcstr other = StringFormat::Wide2UTF8(assoc->SubobjectToAssociate);

      // we can't tell yet if this is a local root signature or not so we have to store it regardless
      {
        // if there are no exports this is an explicit default association, but we don't know if
        // it's for a local root signature...
        if(assoc->NumExports == NULL)
        {
          explicitDefaultDxilAssocs.push_back(other);
        }
        else
        {
          // otherwise record the explicit associations - these may refer to exports that
          // haven't been seen yet so we record them locally
          for(UINT e = 0; e < assoc->NumExports; e++)
            explicitDxilAssocs.push_back({StringFormat::Wide2UTF8(assoc->pExports[e]), other});
        }
      }
    }
  }

  // now that we have all exports registered, apply all associations we have in order of
  // priority to get the right

  for(size_t i = 0; i < explicitRootSigAssocs.size(); i++)
  {
    ApplyRoot(SubObjectPriority::CodeExplicitAssociation, explicitRootSigAssocs[i].first,
              explicitRootSigAssocs[i].second);
  }

  if(explicitDefault)
  {
    ApplyDefaultRoot(SubObjectPriority::CodeExplicitDefault, defaultRoot);
  }
  // shouldn't be possible to have both explicit and implicit defaults?
  else if(unassocDefaultValid)
  {
    ApplyDefaultRoot(SubObjectPriority::CodeImplicitDefault, defaultRoot);
  }

  for(size_t i = 0; i < explicitDxilAssocs.size(); i++)
  {
    auto it = dxilLocalRootSigs.find(explicitDxilAssocs[i].second);

    if(it == dxilLocalRootSigs.end())
      continue;

    uint32_t localRootSigIdx = it->second;

    ApplyRoot(SubObjectPriority::DXILExplicitAssociation, explicitDxilAssocs[i].first,
              localRootSigIdx);
  }

  for(size_t i = 0; i < explicitDefaultDxilAssocs.size(); i++)
  {
    auto it = dxilLocalRootSigs.find(explicitDefaultDxilAssocs[i]);

    if(it == dxilLocalRootSigs.end())
      continue;

    uint32_t localRootSigIdx = it->second;

    ApplyDefaultRoot(SubObjectPriority::DXILExplicitDefault, localRootSigIdx);

    // only expect one local root signature - the array is because we can't tell the type of the
    // default subobject when we encounter it
    break;
  }

  if(unassocDXILDefaultValid)
  {
    ApplyDefaultRoot(SubObjectPriority::DXILImplicitDefault, dxilDefaultRoot);
  }

  // we assume it's not possible to inherit two different explicit associations for a single export

  for(size_t i = 0; i < inheritedRootSigAssocs.size(); i++)
  {
    ApplyRoot(SubObjectPriority::CollectionExplicitAssociation, inheritedRootSigAssocs[i].first,
              inheritedRootSigAssocs[i].second);
  }
  for(size_t i = 0; i < inheritedDXILRootSigAssocs.size(); i++)
  {
    auto it = dxilLocalRootSigs.find(inheritedDXILRootSigAssocs[i].second);

    if(it == dxilLocalRootSigs.end())
      continue;

    uint32_t localRootSigIdx = it->second;

    ApplyRoot(SubObjectPriority::CollectionExplicitAssociation, inheritedDXILRootSigAssocs[i].first,
              localRootSigIdx);
  }

  danglingRootSigAssocs.swap(inheritedRootSigAssocs);
  danglingDXILRootSigAssocs.swap(inheritedDXILRootSigAssocs);
  danglingDXILLocalRootSigs.swap(dxilLocalRootSigs);

  UpdateHitGroupAssociations();
}

void D3D12ShaderExportDatabase::AddExport(const rdcstr &exportName)
{
  bool mangled = false;
  rdcstr unmangledName;

  if(exportName.size() > 2 && exportName[0] == '\x1' && exportName[1] == '?')
  {
    int idx = exportName.indexOf('@');
    if(idx > 2)
    {
      unmangledName = exportName.substr(2, idx - 2);
      mangled = true;
    }
  }

  void *identifier = NULL;
  // shader identifiers seem to be only accessible via unmangled names
  if(m_StateObjectProps)
    identifier = m_StateObjectProps->GetShaderIdentifier(
        StringFormat::UTF82Wide(mangled ? unmangledName : exportName).c_str());
  const bool complete = identifier != NULL;

  {
    // store the wrapped identifier here in this database, ready to return to the application in
    // this object or any child objects.
    wrappedIdentifiers.push_back({objectId, (uint32_t)ownExports.size()});

    // store the unwrapping information to go into the giant lookup table
    ownExports.push_back({});
    // if there's a real identifier then store it. But we track this regardless so that we can
    // know the root signature for hitgroup-component shaders. If this export is inherited then it
    // will be detected as incomplete and copied and patched in the child
    if(identifier)
      memcpy(ownExports.back().real, identifier, sizeof(ShaderIdentifier));
    // a local root signature may never get specified, so default to none
    ownExports.back().rootSigPrio = SubObjectPriority::NotYetDefined;
    ownExports.back().localRootSigIndex = 0xffff;
  }

  exportLookups.emplace_back(exportName, unmangledName, complete);
}

void D3D12ShaderExportDatabase::InheritCollectionExport(D3D12ShaderExportDatabase *existing,
                                                        const rdcstr &nameToExport,
                                                        const rdcstr &nameInExisting)
{
  if(!parents.contains(existing))
  {
    parents.push_back(existing);
    existing->AddRef();
  }

  for(size_t i = 0; i < existing->exportLookups.size(); i++)
  {
    if(existing->exportLookups[i].name == nameInExisting ||
       existing->exportLookups[i].altName == nameInExisting)
    {
      InheritExport(nameInExisting, existing, i);

      // if we renamed, now that we found the right export in the existing collection use the
      // desired name going forward. This may still find the existing identifier as that hasn't
      // necessarily changed
      if(nameToExport != nameInExisting)
      {
        exportLookups.back().name = nameToExport;
        exportLookups.back().altName.clear();

        if(exportLookups.back().hitgroup)
          hitGroups.back().first = nameToExport;
      }
    }
  }
}

void D3D12ShaderExportDatabase::InheritExport(const rdcstr &exportName,
                                              D3D12ShaderExportDatabase *existing, size_t i)
{
  void *identifier = NULL;
  if(m_StateObjectProps)
    identifier = m_StateObjectProps->GetShaderIdentifier(StringFormat::UTF82Wide(exportName).c_str());

  wrappedIdentifiers.push_back(existing->wrappedIdentifiers[i]);
  exportLookups.push_back(existing->exportLookups[i]);

  // if this export wasn't previously complete, consider it exported in this object
  // note that identifier may be NULL if this is a shader that can't be used on its own like any
  // hit, but we want to keep it in our export list so we can track its root signature to update
  // the hit group's root signature. Since there is only one level of collection => RT PSO this
  // won't cause too much wasted exports
  // we don't inherit non-complete identifiers when doing AddToStateObject so this doesn't apply
  if(!exportLookups.back().complete)
  {
    ownExports.push_back({});

    // we expect this identifier to have come from the object we're inheriting
    RDCASSERTEQUAL(wrappedIdentifiers.back().id, existing->objectId);
    // which means we can copy any root signature it had associated even if it wasn't complete
    ownExports.back() = existing->ownExports[wrappedIdentifiers.back().index];

    // now set the identifier, if we got one
    if(identifier)
      memcpy(ownExports.back().real, identifier, sizeof(ShaderIdentifier));

    // and re-point this to point to ourselves when queried as we have the best data for it.
    wrappedIdentifiers.back() = {objectId, (uint32_t)ownExports.size() - 1};

    // if this is an incomplete hitgroup, also grab the hitgroup component data
    if(exportLookups.back().hitgroup)
    {
      for(size_t h = 0; h < existing->hitGroups.size(); h++)
      {
        if(existing->hitGroups[h].first == exportName)
        {
          hitGroups.push_back(existing->hitGroups[h]);
          break;
        }
      }
    }
  }
}

void D3D12ShaderExportDatabase::ApplyRoot(SubObjectPriority priority, const rdcstr &exportName,
                                          uint32_t localRootSigIndex)
{
  for(size_t i = 0; i < exportLookups.size(); i++)
  {
    if(exportLookups[i].name == exportName || exportLookups[i].altName == exportName)
    {
      ApplyRoot(wrappedIdentifiers[i], priority, localRootSigIndex);
      break;
    }
  }
}

void D3D12ShaderExportDatabase::ApplyRoot(const ShaderIdentifier &identifier,
                                          SubObjectPriority priority, uint32_t localRootSigIndex)
{
  if(identifier.id == objectId)
  {
    // set this anywhere we have a looser/lower priority association already (including the most
    // common case presumably where one isn't set at all)
    ExportedIdentifier &exported = ownExports[identifier.index];
    if(exported.rootSigPrio < priority)
    {
      exported.rootSigPrio = priority;
      exported.localRootSigIndex = (uint16_t)localRootSigIndex;
    }
  }
}

void D3D12ShaderExportDatabase::AddLastHitGroupShaders(rdcarray<rdcstr> &&shaders)
{
  exportLookups.back().hitgroup = true;
  hitGroups.emplace_back(exportLookups.back().name, shaders);
}

void D3D12ShaderExportDatabase::UpdateHitGroupAssociations()
{
  // for each hit group
  for(size_t h = 0; h < hitGroups.size(); h++)
  {
    // find it in the exports, as it could have been dangling before
    for(size_t e = 0; e < exportLookups.size(); e++)
    {
      if(hitGroups[h].first == exportLookups[e].name)
      {
        // if the export is our own (ie. not complete and finished in a parent), we might need to
        // update its root sig
        if(wrappedIdentifiers[e].id == objectId)
        {
          // if the hit group got a code association already we assume it must match, but a DXIL
          // association or a default association could be overridden since it's unclear if a
          // hitgroup is a 'candidate' for default
          if(ownExports[wrappedIdentifiers[e].index].rootSigPrio !=
             SubObjectPriority::CodeExplicitAssociation)
          {
            // for each export, find it and try to update the root signature
            for(const rdcstr &shaderExport : hitGroups[h].second)
            {
              for(size_t e2 = 0; e2 < exportLookups.size(); e2++)
              {
                if(shaderExport == exportLookups[e2].name || shaderExport == exportLookups[e2].altName)
                {
                  RDCASSERTEQUAL(wrappedIdentifiers[e2].id, objectId);
                  uint32_t idx = wrappedIdentifiers[e2].index;
                  ApplyRoot(wrappedIdentifiers[e], ownExports[idx].rootSigPrio,
                            ownExports[idx].localRootSigIndex);

                  // don't keep looking at exports, we found this shader
                  break;
                }
              }

              // if we've inherited an explicit code association from a component shader, that
              // also must match so we can stop looking. Otherwise we keep looking to try and find
              // a 'better' association that can't be overridden
              if(ownExports[wrappedIdentifiers[e].index].rootSigPrio ==
                 SubObjectPriority::CodeExplicitAssociation)
                break;
            }
          }
        }

        // found this hit group, don't keep looking
        break;
      }
    }
  }
}

void D3D12ShaderExportDatabase::InheritAllCollectionExports(D3D12ShaderExportDatabase *existing)
{
  if(!parents.contains(existing))
  {
    parents.push_back(existing);
    existing->AddRef();
  }

  wrappedIdentifiers.reserve(wrappedIdentifiers.size() + existing->wrappedIdentifiers.size());
  exportLookups.reserve(exportLookups.size() + existing->exportLookups.size());
  for(size_t i = 0; i < existing->exportLookups.size(); i++)
  {
    InheritExport(existing->exportLookups[i].name, existing, i);
  }
}

void D3D12ShaderExportDatabase::ApplyDefaultRoot(SubObjectPriority priority,
                                                 uint32_t localRootSigIndex)
{
  for(size_t i = 0; i < wrappedIdentifiers.size(); i++)
    ApplyRoot(wrappedIdentifiers[i], priority, localRootSigIndex);
}

UINT GetPlaneForSubresource(ID3D12Resource *res, int Subresource)
{
  D3D12_RESOURCE_DESC desc = res->GetDesc();

  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    return 0;

  int mipLevels = desc.MipLevels;

  if(mipLevels == 0)
    mipLevels = CalcNumMips((int)desc.Width, 1, 1);

  UINT arraySlices = desc.DepthOrArraySize;
  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
    arraySlices = 1;

  return Subresource / (mipLevels * arraySlices);
}

UINT GetMipForSubresource(ID3D12Resource *res, int Subresource)
{
  D3D12_RESOURCE_DESC desc = res->GetDesc();

  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    return Subresource;

  int mipLevels = desc.MipLevels;

  if(mipLevels == 0)
    mipLevels = CalcNumMips((int)desc.Width, 1, 1);

  return (Subresource % mipLevels);
}

UINT GetSliceForSubresource(ID3D12Resource *res, int Subresource)
{
  D3D12_RESOURCE_DESC desc = res->GetDesc();

  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    return Subresource;

  int mipLevels = desc.MipLevels;

  if(mipLevels == 0)
    mipLevels = CalcNumMips((int)desc.Width, 1, 1);

  return (Subresource / mipLevels) % desc.DepthOrArraySize;
}

UINT GetMipForDsv(const D3D12_DEPTH_STENCIL_VIEW_DESC &view)
{
  switch(view.ViewDimension)
  {
    case D3D12_DSV_DIMENSION_TEXTURE1D: return view.Texture1D.MipSlice;
    case D3D12_DSV_DIMENSION_TEXTURE1DARRAY: return view.Texture1DArray.MipSlice;
    case D3D12_DSV_DIMENSION_TEXTURE2D: return view.Texture2D.MipSlice;
    case D3D12_DSV_DIMENSION_TEXTURE2DARRAY: return view.Texture2DArray.MipSlice;
    default: return 0;
  }
}

UINT GetSliceForDsv(const D3D12_DEPTH_STENCIL_VIEW_DESC &view)
{
  switch(view.ViewDimension)
  {
    case D3D12_DSV_DIMENSION_TEXTURE1DARRAY: return view.Texture1DArray.FirstArraySlice;
    case D3D12_DSV_DIMENSION_TEXTURE2DARRAY: return view.Texture2DArray.FirstArraySlice;
    case D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY: return view.Texture2DMSArray.FirstArraySlice;
    default: return 0;
  }
}

UINT GetMipForRtv(const D3D12_RENDER_TARGET_VIEW_DESC &view)
{
  switch(view.ViewDimension)
  {
    case D3D12_RTV_DIMENSION_TEXTURE1D: return view.Texture1D.MipSlice;
    case D3D12_RTV_DIMENSION_TEXTURE1DARRAY: return view.Texture1DArray.MipSlice;
    case D3D12_RTV_DIMENSION_TEXTURE2D: return view.Texture2D.MipSlice;
    case D3D12_RTV_DIMENSION_TEXTURE2DARRAY: return view.Texture2DArray.MipSlice;
    case D3D12_RTV_DIMENSION_TEXTURE3D: return view.Texture3D.MipSlice;
    default: return 0;
  }
}
UINT GetSliceForRtv(const D3D12_RENDER_TARGET_VIEW_DESC &view)
{
  switch(view.ViewDimension)
  {
    case D3D12_RTV_DIMENSION_TEXTURE1DARRAY: return view.Texture1DArray.FirstArraySlice;
    case D3D12_RTV_DIMENSION_TEXTURE2DARRAY: return view.Texture2DArray.FirstArraySlice;
    case D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY: return view.Texture2DMSArray.FirstArraySlice;
    default: return 0;
  }
}

D3D12_SHADER_RESOURCE_VIEW_DESC MakeSRVDesc(const D3D12_RESOURCE_DESC &desc)
{
  D3D12_SHADER_RESOURCE_VIEW_DESC ret = {};

  ret.Format = desc.Format;
  ret.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

  bool arrayed = desc.DepthOrArraySize > 1;

  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
  {
    // I don't think it's possible to create a SRV/SRV of a buffer with a NULL desc, but the docs
    // and debug layer are quite hard to be sure. Put in something sensible.

    ret.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    ret.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
    ret.Buffer.StructureByteStride = 16;
    ret.Buffer.FirstElement = 0;
    ret.Buffer.NumElements = (UINT)desc.Width / 16;
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D)
  {
    ret.ViewDimension = arrayed ? D3D12_SRV_DIMENSION_TEXTURE1DARRAY : D3D12_SRV_DIMENSION_TEXTURE1D;

    // shared between arrayed and not
    ret.Texture1D.MipLevels = desc.MipLevels;

    if(arrayed)
      ret.Texture1DArray.ArraySize = desc.DepthOrArraySize;
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
  {
    if(desc.SampleDesc.Count > 1)
    {
      ret.ViewDimension =
          arrayed ? D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY : D3D12_SRV_DIMENSION_TEXTURE2DMS;

      if(arrayed)
        ret.Texture2DMSArray.ArraySize = desc.DepthOrArraySize;
    }
    else
    {
      ret.ViewDimension =
          arrayed ? D3D12_SRV_DIMENSION_TEXTURE2DARRAY : D3D12_SRV_DIMENSION_TEXTURE2D;

      // shared between arrayed and not
      ret.Texture2D.MipLevels = desc.MipLevels;

      if(arrayed)
        ret.Texture2DArray.ArraySize = desc.DepthOrArraySize;
    }
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
  {
    ret.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;

    ret.Texture3D.MipLevels = desc.MipLevels;
  }

  return ret;
}

D3D12_UNORDERED_ACCESS_VIEW_DESC MakeUAVDesc(const D3D12_RESOURCE_DESC &desc)
{
  D3D12_UNORDERED_ACCESS_VIEW_DESC ret = {};

  ret.Format = desc.Format;

  bool arrayed = desc.DepthOrArraySize > 1;

  if(desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
  {
    // I don't think it's possible to create a UAV/SRV of a buffer with a NULL desc, but the docs
    // and debug layer are quite hard to be sure. Put in something sensible.

    ret.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    ret.Buffer.NumElements = (UINT)desc.Width;
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D)
  {
    ret.ViewDimension = arrayed ? D3D12_UAV_DIMENSION_TEXTURE1DARRAY : D3D12_UAV_DIMENSION_TEXTURE1D;

    if(arrayed)
      ret.Texture1DArray.ArraySize = desc.DepthOrArraySize;
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
  {
    if(desc.SampleDesc.Count > 1)
    {
      ret.ViewDimension =
          arrayed ? D3D12_UAV_DIMENSION_TEXTURE2DMSARRAY : D3D12_UAV_DIMENSION_TEXTURE2DMS;

      if(arrayed)
        ret.Texture2DMSArray.ArraySize = desc.DepthOrArraySize;
    }
    else
    {
      ret.ViewDimension =
          arrayed ? D3D12_UAV_DIMENSION_TEXTURE2DARRAY : D3D12_UAV_DIMENSION_TEXTURE2D;

      if(arrayed)
        ret.Texture2DArray.ArraySize = desc.DepthOrArraySize;
    }
  }
  else if(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
  {
    ret.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;

    ret.Texture3D.WSize = desc.DepthOrArraySize;
  }

  return ret;
}

UINT64 WrappedID3D12QueryHeap::GetResolveDataSize() const
{
  switch(m_Type)
  {
    case D3D12_QUERY_HEAP_TYPE_OCCLUSION: return sizeof(UINT64); break;
    case D3D12_QUERY_HEAP_TYPE_TIMESTAMP: return sizeof(UINT64); break;
    case D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS:
      return sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
      break;
    case D3D12_QUERY_HEAP_TYPE_SO_STATISTICS: return sizeof(D3D12_QUERY_DATA_SO_STATISTICS); break;
    case D3D12_QUERY_HEAP_TYPE_VIDEO_DECODE_STATISTICS:
      // return sizeof(D3D12_QUERY_DATA_VIDEO_DECODE_STATISTICS);
      return sizeof(UINT64) * 3;
      break;
    case D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP: return sizeof(UINT64); break;
    case D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS1:
      return sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS1);
      break;
  }

  return sizeof(UINT64);
}

UINT64 WrappedID3D12QueryHeap::GetResolveBufferSize() const
{
  return m_Valid.size() * GetResolveDataSize();
}

bool WrappedID3D12QueryHeap::HasValidQueriesToSave() const
{
  for(UINT i = 0; i < m_Valid.size(); i++)
  {
    if(m_Valid[i] != InvalidQueryType && CanCheckpointQuery(i, m_Valid[i]))
      return true;
  }
  return false;
}

void WrappedID3D12QueryHeap::SaveValidQueries(ID3D12GraphicsCommandList *unwrappedList,
                                              ID3D12Resource *unwrappedDestBuf)
{
  UINT64 stride = GetResolveDataSize();

  // find contiguous ranges, for sensible applications there should only be a few ranges rather than scattered queries.
  for(UINT i = 0; i < m_Valid.size();)
  {
    // Only resolve query types compatible with the internal DIRECT command list
    if(m_Valid[i] != InvalidQueryType && CanCheckpointQuery(i, m_Valid[i]))
    {
      UINT start = i;

      // find the range of queries of the same type - even in an 'occlusion' query heap there could
      // be a mix of binary and non-binary occlusion
      for(; i < m_Valid.size(); i++)
        if(m_Valid[i] != m_Valid[start] || !CanCheckpointQuery(i, m_Valid[i]))
          break;

      UINT num = i - start;

      unwrappedList->ResolveQueryData(GetReal(), m_Valid[start], start, num, unwrappedDestBuf,
                                      stride * start);
    }
    else
    {
      i++;
    }
  }
}

static UINT QueryResolveRunEnd(const rdcarray<D3D12_QUERY_TYPE> &valid, UINT start, UINT end)
{
  UINT next = start + 1;
  while(next < end && valid[next] == valid[start])
    next++;
  return next;
}

bool WrappedID3D12QueryHeap::CanCheckpointQuery(UINT index, D3D12_QUERY_TYPE type) const
{
  if(index >= m_Valid.size() || m_Valid[index] != type)
    return false;
  // Saved results are resolved on the internal DIRECT queue. Copy-queue timestamps, video
  // queries and newer query types require their own compatible queue/feature handling.
  switch(m_Type)
  {
    case D3D12_QUERY_HEAP_TYPE_TIMESTAMP: return type == D3D12_QUERY_TYPE_TIMESTAMP;
    case D3D12_QUERY_HEAP_TYPE_OCCLUSION:
      return type == D3D12_QUERY_TYPE_OCCLUSION || type == D3D12_QUERY_TYPE_BINARY_OCCLUSION;
    case D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS:
      return type == D3D12_QUERY_TYPE_PIPELINE_STATISTICS;
    case D3D12_QUERY_HEAP_TYPE_SO_STATISTICS:
      return type >= D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0 &&
             type <= D3D12_QUERY_TYPE_SO_STATISTICS_STREAM3;
    default: return false;
  }
}

void WrappedID3D12QueryHeap::ResolveValidQueryData(ID3D12GraphicsCommandList *list,
                                                   D3D12_QUERY_TYPE Type, UINT StartIndex,
                                                   UINT NumQueries, ID3D12Resource *destBuf,
                                                   UINT64 destOffs, ResourceId baked,
                                                   uint32_t relativeEvent)
{
  UINT64 stride = GetResolveDataSize();

  if(StartIndex > m_Valid.size() || NumQueries > m_Valid.size() - StartIndex)
  {
    RDCERR("Query resolve range %u + %u exceeds heap size %zu", StartIndex, NumQueries,
           m_Valid.size());
    return;
  }

  // find contiguous ranges, for sensible applications there should only be a few ranges rather than scattered queries.
  UINT runEnd = StartIndex;
  for(UINT i = StartIndex, end = StartIndex + NumQueries; i < end;)
  {
    // doesn't matter if the query is valid or not we will still need to resolve it
    UINT start = i;

    // Coalesce only within this request. Extending to the end of a same-type heap would resolve
    // additional native queries and overwrite bytes past the application's destination range.
    ID3D12Resource *saved = NULL;
    UINT64 savedOffset = 0;
    m_pDevice->GetReplayCheckpointQueryResult(baked, relativeEvent, GetResourceID(), start,
                                             saved, savedOffset);
    if(start == runEnd)
      runEnd = QueryResolveRunEnd(m_Valid, start, end);
    i = start + 1;
    for(; i < runEnd; i++)
    {
      ID3D12Resource *next = NULL;
      UINT64 nextOffset = 0;
      m_pDevice->GetReplayCheckpointQueryResult(baked, relativeEvent, GetResourceID(), i,
                                               next, nextOffset);
      if(next != saved || (saved && nextOffset != savedOffset + stride * (i - start)))
        break;
    }

    UINT num = i - start;

    // if the query range is valid, resolve it normally
    if(saved)
      Unwrap(list)->CopyBufferRegion(Unwrap(destBuf), destOffs + stride * (start - StartIndex),
                                     saved, savedOffset, stride * num);
    else if(m_Valid[start] != InvalidQueryType)
      Unwrap(list)->ResolveQueryData(GetReal(), m_Valid[start], start, num, Unwrap(destBuf),
                                     destOffs + stride * (start - StartIndex));
    else if(m_SavedResults)
      Unwrap(list)->CopyBufferRegion(Unwrap(destBuf), destOffs + stride * (start - StartIndex),
                                     Unwrap(m_SavedResults), stride * start, stride * num);
  }
}

#if ENABLED(ENABLE_UNIT_TESTS)
TEST_CASE("D3D12 query resolve runs stay within the requested destination range",
          "[d3d12][replay][checkpoint]")
{
  rdcarray<D3D12_QUERY_TYPE> valid = {
      D3D12_QUERY_TYPE_OCCLUSION, D3D12_QUERY_TYPE_OCCLUSION, D3D12_QUERY_TYPE_OCCLUSION,
      D3D12_QUERY_TYPE_BINARY_OCCLUSION, D3D12_QUERY_TYPE_BINARY_OCCLUSION};
  CHECK(QueryResolveRunEnd(valid, 0, 1) == 1);
  CHECK(QueryResolveRunEnd(valid, 1, 2) == 2);
  CHECK(QueryResolveRunEnd(valid, 0, 5) == 3);
  CHECK(QueryResolveRunEnd(valid, 3, 4) == 4);
  CHECK(QueryResolveRunEnd(valid, 3, 5) == 5);
}
#endif
