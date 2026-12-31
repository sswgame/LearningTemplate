#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMaterialRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief (셰이더 경로 해시, define 해시)의 퍼뮤테이션 해시입니다. 머티리얼에서 묻는 길과 미리 만들기 값의 길이 같은 식을 쓴다. */
        uint64 combinePermutationHash( uint64 shaderPathHash, uint64 defineHash, bool bAppearanceDither )
        {
            uint64 hash = Hash::compute<HashAlgorithm::Local>( shaderPathHash, defineHash );
            if ( bAppearanceDither )
                hash = Hash::compute<HashAlgorithm::Local>( hash, hashed_string( kAppearanceDitherDefine ).getHash() );
            return hash;
        }

        /** @brief `GPUShaderPermutation::_psoHash` 를 냅니다. 표지를 뺀 define 은 쿠커가 셰이더를 찾는 해시와 같은 함수로 접는다(차례 · `FOO` 대 `FOO=1` 무관). */
        uint64 computePSOHash( const GPUShaderPermutation& permutation )
        {
            const uint64 defineHash = ShaderCooker::computePermutationHash( MaterialPermutation::makeShaderDefines( permutation._listDefine ) );
            return Hash::compute<HashAlgorithm::Local>( Hash::compute( permutation._shaderPath, TextCase::Exact ), defineHash, permutation._renderStateOverride.computeHash() );
        }

        /** @brief 경로 · define · 렌더 상태를 채운 @p inoutPermutation 에 등장 디더 define 과 PSO 해시를 마저 적습니다. 쿠커도 디더를 머티리얼 define 끝에 붙인다(`ShaderCookRequest`). */
        void finishShaderPermutation( bool bAppearanceDither, GPUShaderPermutation& inoutPermutation )
        {
            if ( bAppearanceDither )
                inoutPermutation._listDefine.push_back( string( kAppearanceDitherDefine ) );
            inoutPermutation._psoHash = computePSOHash( inoutPermutation );
        }
    } // namespace

    uint64 GPUMaterialRegistry::computePermutationHashFor( const Material* pMaterial, const MaterialInstance* pInstance, bool bAppearanceDither )
    {
        if ( pMaterial == nullptr )
            return 0;
        // 인스턴스가 있으면 그 해시를 쓴다. 키워드 오버라이드가 퍼뮤테이션을 바꾸고, 그 해시는 부모의 것을 이미 포함한다.
        const uint64 defineHash = ( pInstance != nullptr ) ? pInstance->getPermutationHash() : pMaterial->getPermutationHash();
        return combinePermutationHash( pMaterial->getShaderPathHash(), defineHash, bAppearanceDither );
    }

    GPUShaderPermutation GPUMaterialRegistry::makeShaderPermutation( const MaterialPSOWarmEntry& entry, bool bAppearanceDither )
    {
        GPUShaderPermutation permutation{};
        permutation._shaderPath          = entry._shaderPath;
        permutation._listDefine          = entry._listDefine;
        permutation._renderStateOverride = entry._renderStateOverride;
        finishShaderPermutation( bAppearanceDither, permutation );
        return permutation;
    }

    GPUShaderPermutation GPUMaterialRegistry::makeShaderPermutation( const Material& material, const MaterialInstance* pInstance, bool bAppearanceDither )
    {
        GPUShaderPermutation permutation{};
        permutation._shaderPath          = material.getShaderPath();
        permutation._listDefine          = ( pInstance != nullptr ) ? pInstance->getCachedShaderDefines() : material.getCachedShaderDefines();
        permutation._renderStateOverride = material.getRenderStateOverride(); // 인스턴스는 렌더 상태를 덮지 않는다(`MaterialInstance` 설명)
        finishShaderPermutation( bAppearanceDither, permutation );
        return permutation;
    }

    void GPUMaterialRegistry::reset( GPUSceneSnapshot& inoutSnapshot )
    {
        if ( inoutSnapshot.getMaterialGroups().empty() == false )
            inoutSnapshot.getMutableMaterialGroups().clear();
        _listMaterialGroupState.clear();
        _mapBufferKeyToGroup.clear();
        inoutSnapshot._pListShaderPermutation.reset();
        _mapPermutationToIndex.clear();
        _mapOwnerToElement.clear();
        _listNewElement.clear();
        _bAllElementsStale = SW_TRUE;
    }

    uint32 GPUMaterialRegistry::getOrCreateMaterialGroup( const Material* pMaterial, GPUSceneSnapshot& inoutSnapshot )
    {
        if ( pMaterial == nullptr )
            return kInvalidMaterialGroup;
        // 정적 define 이 원소 구조체를 넓히므로(`MATERIAL_TEAM_MASK`) 같은 셰이더도 stride 가 다를 수 있다. 한 버퍼에 섞으면 좁은 쪽 셰이더가 어긋난 원소를 읽는다.
        const uint64 bufferKey = Hash::compute<HashAlgorithm::Local>( pMaterial->getShaderPathHash(), static_cast<uint64>( pMaterial->getElementStride() ) );
        const auto   it        = _mapBufferKeyToGroup.find( bufferKey );
        if ( it != _mapBufferKeyToGroup.end() )
            return it->second;

        GPUMaterialGroup group{};
        group._shaderPath                   = pMaterial->getShaderPath();
        group._bufferKey                    = bufferKey;
        vector<GPUMaterialGroup>& listGroup = inoutSnapshot.getMutableMaterialGroups();
        listGroup.push_back( std::move( group ) );
        _listMaterialGroupState.emplace_back();
        const uint32 groupIndex = static_cast<uint32>( listGroup.size() - 1 );
        _mapBufferKeyToGroup.emplace( bufferKey, groupIndex );
        return groupIndex;
    }

    uint32 GPUMaterialRegistry::getOrCreateShaderPermutation( const Material* pMaterial, const MaterialInstance* pInstance, bool bAppearanceDither, GPUSceneSnapshot& inoutSnapshot )
    {
        if ( pMaterial == nullptr )
            return kInvalidShaderPermutation;
        const uint64 hash = computePermutationHashFor( pMaterial, pInstance, bAppearanceDither );
        const auto   it   = _mapPermutationToIndex.find( hash );
        if ( it != _mapPermutationToIndex.end() )
        {
            // 같은 해시(같은 셰이더 · define · 렌더 상태)를 런타임 스위치 없는 머티리얼(임포트한 아바타의 구운 외곽선)이 먼저 올렸으면 기본 변형이 비어 있다. 기본 변형을 아는 머티리얼이 채운다.
            // 비워 두면 한 빌드 안의 배치 순서가 대신 그리기 여부를 정한다. 채운 뒤에는 이 분기에 들지 않는다.
            const uint32 index        = it->second;
            const bool   bBaseMissing = inoutSnapshot._pListShaderPermutation != nullptr && index < inoutSnapshot._pListShaderPermutation->size() &&
                                        ( *inoutSnapshot._pListShaderPermutation )[index]._basePermutation == kInvalidShaderPermutation;
            if ( bBaseMissing && pMaterial->getPermutations().hasEnabledCookedRuntimeSwitch() )
            {
                shared_ptr<vector<GPUShaderPermutation>> pList     = make_shared<vector<GPUShaderPermutation>>( *inoutSnapshot._pListShaderPermutation );
                const uint32                             baseIndex = addBasePermutation( *pMaterial, hash, *pList );
                if ( baseIndex != kInvalidShaderPermutation )
                {
                    ( *pList )[index]._basePermutation    = baseIndex;
                    inoutSnapshot._pListShaderPermutation = pList;
                }
            }
            return index;
        }

        GPUShaderPermutation permutation        = makeShaderPermutation( *pMaterial, pInstance, bAppearanceDither );
        const uint64         previousDefineHash = ( pInstance != nullptr ) ? pInstance->getPreviousPermutationHash() : pMaterial->getPreviousPermutationHash();
        if ( previousDefineHash != 0 )
        {
            // 직전 변형의 PSO 키는 목록에 남은 그 변형에서 읽는다(머티리얼은 직전 define 목록이 아니라 그 해시만 남긴다). 목록을 비운 뒤(씬 교체)면 기본 변형이 대신한다.
            const auto itPrevious = _mapPermutationToIndex.find( combinePermutationHash( pMaterial->getShaderPathHash(), previousDefineHash, bAppearanceDither ) );
            if ( itPrevious != _mapPermutationToIndex.end() && inoutSnapshot._pListShaderPermutation != nullptr )
            {
                const uint64 previousPSOHash = ( *inoutSnapshot._pListShaderPermutation )[itPrevious->second]._psoHash;
                if ( previousPSOHash != permutation._psoHash )
                    permutation._fallbackPSOHash = previousPSOHash;
            }
        }

        // copy-on-write: 목록은 RT 와 공유하므로 제자리에 추가하지 않는다. 새 퍼뮤테이션은 드물어(머티리얼 종류만큼) 복사가 싸다.
        shared_ptr<vector<GPUShaderPermutation>> pList = ( inoutSnapshot._pListShaderPermutation != nullptr )
                                                           ? make_shared<vector<GPUShaderPermutation>>( *inoutSnapshot._pListShaderPermutation )
                                                           : make_shared<vector<GPUShaderPermutation>>();
        permutation._basePermutation                   = addBasePermutation( *pMaterial, hash, *pList );
        pList->push_back( std::move( permutation ) );
        inoutSnapshot._pListShaderPermutation = pList;

        const uint32 index = static_cast<uint32>( pList->size() - 1 );
        _mapPermutationToIndex.emplace( hash, index );
        return index;
    }

    uint32 GPUMaterialRegistry::addBasePermutation( const Material& material, uint64 hash, vector<GPUShaderPermutation>& inoutList )
    {
        // 기본 변형(런타임 스위치 끔 · 디더 없음)을 같은 목록에 둔다. 이 변형의 PSO 가 준비되기 전에 대신 그린다. 배치가 가리키지 않아도 PSO 를 만들 define 이 필요하다.
        GPUShaderPermutation basePermutation{};
        material.computeBaseShaderDefines( basePermutation._listDefine );
        const uint64 baseHash = combinePermutationHash( material.getShaderPathHash(), material.computePermutationHash( basePermutation._listDefine ), false );
        if ( baseHash == hash )
            return kInvalidShaderPermutation;
        const auto itBase = _mapPermutationToIndex.find( baseHash );
        if ( itBase != _mapPermutationToIndex.end() )
            return itBase->second;
        basePermutation._shaderPath          = material.getShaderPath(); // `makeShaderPermutation` 과 같은 출처
        basePermutation._renderStateOverride = material.getRenderStateOverride();
        basePermutation._psoHash             = computePSOHash( basePermutation );
        const uint32 baseIndex               = static_cast<uint32>( inoutList.size() );
        _mapPermutationToIndex.emplace( baseHash, baseIndex );
        inoutList.push_back( std::move( basePermutation ) );
        return baseIndex;
    }

    void GPUMaterialRegistry::beginBuild()
    {
        ++_buildCounter;
        for ( MaterialGroupState& state : _listMaterialGroupState )
        {
            state._bHasLast = SW_FALSE;
        }
    }

    uint32 GPUMaterialRegistry::assignMaterialElement( const shared_ptr<Material>& material, const shared_ptr<MaterialInstance>& instance, uint32 groupIndex,
                                                       GPUSceneSnapshot& inoutSnapshot )
    {
        Material* const         pMaterial             = material.get();
        MaterialInstance* const pInstance             = instance.get();
        const bool              bInvalidMaterialGroup = pMaterial == nullptr || groupIndex >= inoutSnapshot.getMaterialGroups().size() || groupIndex >= _listMaterialGroupState.size();
        // 0 을 돌려주면 그룹의 0 번 원소(다른 머티리얼)로 그려진다. 부르는 쪽은 이 인스턴스를 구멍으로 싣는다.
        if ( bInvalidMaterialGroup )
        {
            SW_LOG_ERROR_ID( "GPUMaterialRegistry.InvalidMaterialGroup", "Material element requested without a material or with group %# of %# - the instance is not drawn", groupIndex,
                             static_cast<uint32>( _listMaterialGroupState.size() ) );
            return kInvalidMaterialElement;
        }
        MaterialGroupState&         state = _listMaterialGroupState[groupIndex];
        const GPUMaterialElementKey key{ pMaterial, pInstance };
        // 배치 안의 인스턴스는 같은 원소를 연속으로 조회한다. 포인터 비교 한 번으로 끝낸다.
        if ( state._bHasLast != SW_FALSE && state._lastKey == key )
            return state._lastIndex;
        const auto it = state._mapEntryToIndex.find( key );
        uint32     elementIndex{ 0 };
        if ( it != state._mapEntryToIndex.end() )
        {
            elementIndex = it->second;
        }
        else
        {
            // 회수된 슬롯을 먼저 재사용한다. 새 슬롯만 늘리면 버퍼가 단조 증가한다. 사본은 이번 빌드의 `refreshMaterialBindings` 가 채운다.
            // 그룹 목록은 새 원소가 생길 때만 고친다(공유 중이면 이때 베낀다 — `GPUSceneSnapshot::getMutableMaterialGroups`).
            GPUMaterialGroup& group = inoutSnapshot.getMutableMaterialGroups()[groupIndex];
            elementIndex            = state._freeEntry.allocate( group._listEntry, GPUMaterialGroup::Element{ key, MaterialRenderBinding{} } );
            if ( elementIndex >= state._listEntryRecord.size() )
                state._listEntryRecord.resize( elementIndex + 1 );
            state._listEntryRecord[elementIndex] = ElementRecord{ material, instance, 0 }; // 소유가 키(생포인터)를 살려 둔다 — 회수 전에는 키가 가리키는 것이 사라지지 않는다
            state._mapEntryToIndex.emplace( key, elementIndex );
            // 새 원소의 사본은 비었다 — 이번 맞추기가 이 원소를 맞춘다. 주인 → 원소 표에도 올려 값이 바뀌면 이 원소만 다시 맞춘다.
            const ElementRef ref{ groupIndex, elementIndex };
            _listNewElement.push_back( ref );
            _mapOwnerToElement[static_cast<const void*>( pMaterial )].push_back( ref );
            if ( pInstance != nullptr )
                _mapOwnerToElement[static_cast<const void*>( pInstance )].push_back( ref );
        }
        state._listEntryRecord[elementIndex]._lastUsedBuild = _buildCounter;
        state._lastKey                                      = key;
        state._lastIndex                                    = elementIndex;
        state._bHasLast                                     = SW_TRUE;
        return elementIndex;
    }

    void GPUMaterialRegistry::markBatchElements( const vector<GPUMeshBatch>& listBatch, const vector<GPUInstanceDirtyRange>& listBatchElementRange,
                                                 const vector<uint32>& listBatchElementIndex )
    {
        ++_buildCounter;
        const size_t batchCount = MathUtil::min( listBatch.size(), listBatchElementRange.size() );
        for ( size_t batchIndex = 0; batchIndex < batchCount; ++batchIndex )
        {
            const uint32 groupIndex = listBatch[batchIndex]._materialGroup;
            if ( groupIndex >= _listMaterialGroupState.size() )
                continue;
            MaterialGroupState&          state = _listMaterialGroupState[groupIndex];
            const GPUInstanceDirtyRange& range = listBatchElementRange[batchIndex];
            for ( uint32 entry = range._start; entry < range._start + range._count && entry < listBatchElementIndex.size(); ++entry )
            {
                const uint32 elementIndex = listBatchElementIndex[entry];
                if ( elementIndex < state._listEntryRecord.size() )
                    state._listEntryRecord[elementIndex]._lastUsedBuild = _buildCounter;
            }
        }
    }

    void GPUMaterialRegistry::freeUnusedMaterialElements( GPUSceneSnapshot& inoutSnapshot )
    {
        // 이번 빌드에서 쓰이지 않은 원소는 바로 지우지 않는다. 아직 GPU 가 읽는 중인 프레임이 있을 수 있다.
        // 패킷 링 깊이(constant::render::kRenderFrameQueueDepth)와 같은 지연 기준을 쓴다. 큐에 있는 패킷이 아직 원소를 읽을 수 있다.
        if ( _buildCounter <= constant::render::kRenderFrameQueueDepth )
            return;
        const uint64 staleBefore = _buildCounter - constant::render::kRenderFrameQueueDepth;

        // 그룹 목록은 회수할 원소가 있을 때만 고친다(공유 중이면 그때 베낀다). 베끼면 옛 목록은 다른 쪽이 놓을 수 있으므로 참조를 들고 있지 않고 매번 다시 읽는다.
        const size_t groupCount = MathUtil::min( inoutSnapshot.getMaterialGroups().size(), _listMaterialGroupState.size() );
        _uniqueFreedOwnerScratch.clear();
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            MaterialGroupState& state      = _listMaterialGroupState[groupIndex];
            const uint32        entryCount = static_cast<uint32>( inoutSnapshot.getMaterialGroups()[groupIndex]._listEntry.size() );
            for ( uint32 index = 0; index < entryCount; ++index )
            {
                const GPUMaterialElementKey key = inoutSnapshot.getMaterialGroups()[groupIndex]._listEntry[index]._key;
                if ( key._pMaterial == nullptr )
                    continue;
                if ( index < state._listEntryRecord.size() && state._listEntryRecord[index]._lastUsedBuild >= staleBefore )
                    continue;

                state._mapEntryToIndex.erase( key );
                _uniqueFreedOwnerScratch.insert( key._pMaterial );
                if ( key._pInstance != nullptr )
                    _uniqueFreedOwnerScratch.insert( key._pInstance );
                // 슬롯은 비워 두고 프리리스트로 돌린다. 뒤 원소를 당겨오면 그들의 인덱스가 바뀌어
                // 이미 인스턴스에 기록된 materialIndex 가 엉뚱한 머티리얼을 가리킨다.
                inoutSnapshot.getMutableMaterialGroups()[groupIndex]._listEntry[index] = GPUMaterialGroup::Element{};
                if ( index < state._listEntryRecord.size() )
                    state._listEntryRecord[index] = ElementRecord{};
                state._freeEntry.push( index );
                state._bHasLast = SW_FALSE;
            }
        }
        // 원소마다 주인 목록을 훑으면 인스턴스가 많은 머티리얼에서 회수 수의 제곱으로 는다 — 주인마다 한 번만 훑는다.
        for ( const void* pOwner : _uniqueFreedOwnerScratch )
        {
            unlinkFreedElements( pOwner );
        }
    }

    void GPUMaterialRegistry::unlinkFreedElements( const void* pOwner )
    {
        const auto it = _mapOwnerToElement.find( pOwner );
        if ( it == _mapOwnerToElement.end() )
            return;
        VectorUtil::removeIf( it->second, [this]( const ElementRef& item )
        { return _listMaterialGroupState[item._group]._listEntryRecord[item._index]._material == nullptr; } );
        if ( it->second.empty() )
            _mapOwnerToElement.erase( it );
    }

    bool GPUMaterialRegistry::refreshElement( GPUSceneSnapshot& inoutSnapshot, const ElementRef& ref, const MaterialRenderInputs& inputs ) const
    {
        if ( ref._group >= _listMaterialGroupState.size() || ref._group >= inoutSnapshot.getMaterialGroups().size() )
            return false;
        const MaterialGroupState& state = _listMaterialGroupState[ref._group];
        if ( ref._index >= state._listEntryRecord.size() || ref._index >= inoutSnapshot.getMaterialGroups()[ref._group]._listEntry.size() )
            return false;
        const ElementRecord& record = state._listEntryRecord[ref._index];
        if ( record._material == nullptr )
            return false; // 회수된 칸이다
        MaterialRenderBinding        binding = ( record._instance != nullptr ) ? record._instance->updateRenderBinding( inputs ) : record._material->updateRenderBinding( inputs );
        const MaterialRenderBinding& current = inoutSnapshot.getMaterialGroups()[ref._group]._listEntry[ref._index]._binding;
        if ( binding._proxy == current._proxy && binding._data == current._data )
            return false;
        // 사본이 바뀐 원소가 있을 때만 그룹 목록을 고친다(공유 중이면 그때 베낀다) — 맞추기가 돌아도 값이 그대로면 패킷은 같은 목록을 받는다(렌더 스레드는 목록이 같으면 올리지 않는다).
        inoutSnapshot.getMutableMaterialGroups()[ref._group]._listEntry[ref._index]._binding = std::move( binding );
        return true;
    }

    void GPUMaterialRegistry::refreshMaterialBindings( GPUSceneSnapshot& inoutSnapshot )
    {
        // 입력은 맞추기 전에 읽는다 — 맞추는 중에 오른 번호(인스턴스가 부모의 레이아웃을 맞춤 · 묶음 값을 다시 패킹)는 다음 빌드가 한 번 더 맞춰 수렴한다.
        // 뒤에 읽으면 앞 원소(부모)가 옛 사본을 든 채 건너뛸 수 있다.
        const MaterialRenderInputs inputs        = MaterialRenderInputs::capture();
        const bool                 bInputsSame   = inputs.isSame( _lastRefreshInputs );
        const bool                 bNothingStale = _bAllElementsStale == SW_FALSE && bInputsSame;
        if ( bNothingStale && _listNewElement.empty() )
            return;
        // 바뀐 주인만 맞출 수 있는가 — 레이아웃이 그대로이고 변경 기록이 지난 맞추기 뒤를 모두 덮으며 주인을 모르는 변경이 없어야 한다.
        bool bTargeted = _bAllElementsStale == SW_FALSE && inputs._bKnown == SW_TRUE && _lastRefreshInputs._bKnown == SW_TRUE &&
                         inputs._shaderReflectionGeneration == _lastRefreshInputs._shaderReflectionGeneration;
        _listChangedOwnerScratch.clear();
        if ( bTargeted && bInputsSame == false )
        {
            const MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
            bTargeted                         = pCache != nullptr &&
                                                pCache->getRenderValueLog().collectChangedOwners( _lastRefreshInputs._materialRevision, inputs._materialRevision, _listChangedOwnerScratch );
        }
        _bAllElementsStale = SW_FALSE;
        _lastRefreshInputs = inputs;
        uint32 visitCount  = 0;
        uint32 changeCount = 0;
        if ( bTargeted )
        {
            for ( const ElementRef& ref : _listNewElement )
            {
                ++visitCount;
                changeCount += refreshElement( inoutSnapshot, ref, inputs ) ? 1u : 0u;
            }
            for ( const void* pOwner : _listChangedOwnerScratch )
            {
                const auto it = _mapOwnerToElement.find( pOwner );
                if ( it == _mapOwnerToElement.end() )
                    continue; // 이 장면에 없는 머티리얼이다
                for ( const ElementRef& ref : it->second )
                {
                    ++visitCount;
                    changeCount += refreshElement( inoutSnapshot, ref, inputs ) ? 1u : 0u;
                }
            }
        }
        else
        {
            SW_PROFILE_COUNT( "GT.Material.refreshBindingsAll", 1 );
            // 리플렉션 세대가 바뀌면(핫 리로드 · 매니페스트) 모든 머티리얼이 낡는다. 원소마다 맞추면 리플렉션을 하나씩 기다리므로 부모 머티리얼을 원소 차례로 모아
            // 리플렉션만 나눠 구하고 맞추기는 같은 차례로 한다(`Material::ensureShaderLayouts`). 인스턴스는 부모의 레이아웃을 쓴다(`MaterialInstance::updateRenderBinding`).
            vector<Material*>& listMaterial = _listMaterialScratch;
            listMaterial.clear();
            for ( const MaterialGroupState& state : _listMaterialGroupState )
            {
                for ( const ElementRecord& record : state._listEntryRecord )
                {
                    if ( record._material != nullptr )
                        listMaterial.push_back( record._material.get() );
                }
            }
            Material::ensureShaderLayouts( listMaterial, inputs );
            for ( uint32 groupIndex = 0; groupIndex < _listMaterialGroupState.size(); ++groupIndex )
            {
                const uint32 entryCount = static_cast<uint32>( _listMaterialGroupState[groupIndex]._listEntryRecord.size() );
                for ( uint32 index = 0; index < entryCount; ++index )
                {
                    ++visitCount;
                    changeCount += refreshElement( inoutSnapshot, ElementRef{ groupIndex, index }, inputs ) ? 1u : 0u;
                }
            }
        }
        _listNewElement.clear();
        SW_PROFILE_COUNT( "GT.Material.refreshBindings", 1 );
        SW_PROFILE_COUNT( "GT.Material.refreshVisited", visitCount );
        SW_PROFILE_COUNT( "GT.Material.refreshChanged", changeCount );
    }
} // namespace sw
