#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAssetCacheField{};
        template <>
        constexpr PrivateField<&AssetCacheBase::_pUncountedReason> kAssetCacheField<struct UncountedReason>{};

        struct MemorySnapshotSourcesInternal
        {
            /** @brief 글 칸 하나입니다. */
            static MemorySheet::Row::Cell makeTextCell( string_view value ) { return MemorySheet::Row::Cell{ string{ value }, 0 }; }
            /** @brief 숫자 칸 하나입니다. */
            static MemorySheet::Row::Cell makeNumberCell( uint64 value ) { return MemorySheet::Row::Cell{ string{}, value }; }

            /** @brief 기호를 푼 콜스택 여러 줄을 한 줄로 접습니다(표 칸 · CSV 칸 하나). 빈 줄과 앞뒤 공백은 버린다. */
            static string foldStackText( string_view stackText )
            {
                StringBuilder<constant::buffer::kMax1024> folded;
                for ( const string_view line : StringUtil::split( stackText, "\n", StringUtil::kSplitTrimDropEmpty ) )
                {
                    if ( folded.view().empty() == false )
                        folded.append( " < " );
                    folded.append( line );
                }
                return folded.toString();
            }

            /** @brief 형식 이름 하나의 수 · 바이트입니다(형식 시트의 한 줄). */
            struct TypeCount
            {
                uint64 _count{ 0 };
                uint64 _bytes{ 0 };
            };

            /** @brief @p mapNameToCount 를 이름 순 줄로 시트에 붙입니다. */
            static void appendTypeRows( string_view category, const unordered_map<string, TypeCount>& mapNameToCount, MemorySheet& outSheet )
            {
                vector<string> listName;
                listName.reserve( mapNameToCount.size() );
                for ( const auto& [name, count] : mapNameToCount )
                {
                    listName.push_back( name );
                }
                VectorUtil::sort( listName );
                for ( const string& name : listName )
                {
                    const TypeCount& count = mapNameToCount.find( name )->second;
                    outSheet._listRow.push_back( MemorySheet::Row{
                        { makeTextCell( category ), makeTextCell( name ), makeNumberCell( count._count ), makeNumberCell( count._bytes ) }
                    } );
                }
            }

            /** @brief @p pType 한 개를 @p inoutMap 에 셉니다. 리플렉션 형식이 없으면 `<unreflected>` 로 센다. */
            static void addTypeCount( const TypeInfo* pType, unordered_map<string, TypeCount>& inoutMap )
            {
                TypeCount& count = inoutMap[pType != nullptr ? string{ pType->_name.view() } : string{ "<unreflected>" }];
                ++count._count;
                count._bytes += pType != nullptr ? static_cast<uint64>( pType->_size ) : 0u;
            }

            template <typename Func>
            static void forEachComponent( const GameObjectManager& self, const SceneIterationKey& key, Func&& func )
            {
                self.forEachGameObject( key, [&func]( const GameObject* pVisited )
                {
                    pVisited->forEachComponent( [&func]( const Component* pComp )
                    {
                        func( pComp );
                    } );
                } );
            }
        };
    } // namespace

    MemorySnapshot MemorySnapshotSources::collect( string_view label, string_view source ) const
    {
        MemorySnapshot snapshot{};
        snapshot._label  = string{ label };
        snapshot._source = string{ source };
        collectTags( snapshot.getSheet( MemorySheetType::Tags ) );
        collectAllocationSites( snapshot.getSheet( MemorySheetType::AllocationSites ) );
        collectAssets( snapshot.getSheet( MemorySheetType::Assets ) );
        snapshot._gpuLiveBytes = collectGPUResources( snapshot.getSheet( MemorySheetType::GPUResources ) );
        collectTypes( snapshot.getSheet( MemorySheetType::Types ) );
        collectCaches( snapshot.getSheet( MemorySheetType::Caches ) );
        const uint32 liveColumn = MemorySheetSchema::find( MemorySheetType::Tags )._sizeColumn;
        for ( const MemorySheet::Row& row : snapshot.getSheet( MemorySheetType::Tags )._listRow )
        {
            snapshot._cpuLiveBytes += row._listCell[liveColumn]._value;
        }
        if ( _pGPUTracker != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> description;
            description.appendFormat( "%# (%# size)", _gpuBackendName, EnumNameCache::getEnumName( _pGPUTracker->makeSummary()._sizeBasis ) );
            snapshot._gpuDescription = description.toString();
        }
        return snapshot;
    }

    void MemorySnapshotSources::collectTags( MemorySheet& outSheet ) const
    {
        if ( _pProfiler == nullptr )
            return;
        using Internal = MemorySnapshotSourcesInternal;
        outSheet._listRow.reserve( kMemoryTagCount );
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            const MemoryTag          tag   = static_cast<MemoryTag>( tagIndex );
            const MemoryProfileStats stats = _pProfiler->getStats( tag );
            outSheet._listRow.push_back( MemorySheet::Row{
                { Internal::makeTextCell( Memory::getMemoryTagName( tag ) ), Internal::makeNumberCell( stats._currentAllocatedBytes ),
                 Internal::makeNumberCell( stats._peakAllocatedBytes ), Internal::makeNumberCell( stats._budgetBytes ),
                 Internal::makeNumberCell( stats._currentAllocationCount ), Internal::makeNumberCell( stats._totalAllocationCount ) }
            } );
        }
    }

    void MemorySnapshotSources::collectAllocationSites( MemorySheet& outSheet ) const
    {
        // 콜스택 집계는 세부 추적이 켜져 있을 때만 찬다(`memory.tracking` 과 별개 — 언리얼 Memory Insights 의 콜스택 추적처럼 비용이 커서 늘 켜지 않는다).
        const bool bDetailedTracking = _pProfiler != nullptr && _pProfiler->isDetailedTrackingEnabled();
        if ( bDetailedTracking == false || _allocationSiteLimit == 0 )
            return;
        using Internal                                  = MemorySnapshotSourcesInternal;
        const vector<CallStackAllocationStats> listSite = _pProfiler->getTopCallStacks( MemoryProfiler::TopCallStackOrder::LiveBytes );
        const size_t                           rowCount = listSite.size() < _allocationSiteLimit ? listSite.size() : _allocationSiteLimit;
        outSheet._listRow.reserve( rowCount );
        for ( size_t index = 0; index < rowCount; ++index )
        {
            const CallStackAllocationStats& site = listSite[index];
            // 기호는 여기서 푼다 — 원격 스냅숏은 주소가 아니라 글로 와야 한다(받는 프로세스의 모듈 배치가 다르다).
            outSheet._listRow.push_back( MemorySheet::Row{
                { Internal::makeTextCell( Memory::getMemoryTagName( site._tag ) ), Internal::makeTextCell( Internal::foldStackText( CallStackCapture::symbolize( site._stack ) ) ),
                 Internal::makeNumberCell( site._currentBytes ), Internal::makeNumberCell( site._currentCount ), Internal::makeNumberCell( site._totalBytes ),
                 Internal::makeNumberCell( site._totalCount ) }
            } );
        }
    }

    void MemorySnapshotSources::collectAssets( MemorySheet& outSheet ) const
    {
        using Internal = MemorySnapshotSourcesInternal;
        vector<AssetMemoryEntry> listEntry;
        for ( const AssetCacheBase* pCache : _listAssetCache )
        {
            if ( pCache == nullptr )
                continue;
            listEntry.clear();
            pCache->collectMemoryEntries( listEntry );
            const string_view typeName = pCache->getAssetTypeName();
            for ( const AssetMemoryEntry& entry : listEntry )
            {
                outSheet._listRow.push_back( MemorySheet::Row{
                    { Internal::makeTextCell( typeName ), Internal::makeTextCell( entry._path ), Internal::makeNumberCell( entry._cpuBytes + entry._gpuBytes ),
                     Internal::makeNumberCell( entry._cpuBytes ), Internal::makeNumberCell( entry._gpuBytes ), Internal::makeNumberCell( entry._referenceCount ) }
                } );
            }
        }
    }

    uint64 MemorySnapshotSources::collectGPUResources( MemorySheet& outSheet ) const
    {
        if ( _pGPUTracker == nullptr )
            return 0;
        using Internal = MemorySnapshotSourcesInternal;
        vector<RHIMemoryTracker::ResourceEntry> listEntry;
        _pGPUTracker->collectResources( listEntry );
        // 표 순서는 정체 글 순 — 해시 표의 순서가 파일 · 화면에 나오지 않게.
        VectorUtil::sort( listEntry, []( const RHIMemoryTracker::ResourceEntry& lhs, const RHIMemoryTracker::ResourceEntry& rhs )
        { return lhs._key._space != rhs._key._space ? lhs._key._space < rhs._key._space : lhs._key._id < rhs._key._id; } );
        uint64 totalBytes{ 0 };
        outSheet._listRow.reserve( listEntry.size() );
        for ( const RHIMemoryTracker::ResourceEntry& entry : listEntry )
        {
            StringBuilder<constant::buffer::kMax64> resource;
            if ( entry._key._space == RHIMemoryKeySpace::DeviceObject )
                resource.appendFormat( "%# %llx", EnumNameCache::getEnumName( entry._key._space ), entry._key._id );
            else
                resource.appendFormat( "%# %#", EnumNameCache::getEnumName( entry._key._space ), entry._key._id );
            const bool        bTexture = entry._key._space == RHIMemoryKeySpace::Texture;
            const string_view format   = bTexture ? string_view{ EnumNameCache::getEnumName( entry._shape._format ) } : string_view{};
            outSheet._listRow.push_back( MemorySheet::Row{
                { Internal::makeTextCell( resource.view() ), Internal::makeTextCell( entry._label ), Internal::makeTextCell( EnumNameCache::getEnumName( entry._type ) ),
                 Internal::makeTextCell( format ), Internal::makeNumberCell( entry._shape._width ), Internal::makeNumberCell( entry._shape._height ),
                 Internal::makeNumberCell( entry._shape._arraySize ), Internal::makeNumberCell( entry._shape._mipLevels ), Internal::makeNumberCell( entry._bytes ) }
            } );
            totalBytes += entry._bytes;
        }
        return totalBytes;
    }

    void MemorySnapshotSources::collectTypes( MemorySheet& outSheet ) const
    {
        using Internal = MemorySnapshotSourcesInternal;
        unordered_map<string, Internal::TypeCount> mapObjectType;
        unordered_map<string, Internal::TypeCount> mapComponentType;
        for ( const GameObjectManager* pManager : _listObjectManager )
        {
            if ( pManager == nullptr )
                continue;
            // 공유 잠금 안에서는 이름을 세기만 한다(구조를 바꾸지 않는다 — `ScopedIteration`).
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&mapObjectType]( const GameObject* pObject )
            { Internal::addTypeCount( pObject->getTypeInfo(), mapObjectType ); } );
            MemorySnapshotSourcesInternal::forEachComponent( *pManager, DevSceneIterationAccess::getKey(), [&mapComponentType]( const Component* pComponent )
            { Internal::addTypeCount( pComponent->getCachedTypeInfo(), mapComponentType ); } );
        }
        Internal::appendTypeRows( "GameObject", mapObjectType, outSheet );
        Internal::appendTypeRows( "Component", mapComponentType, outSheet );
    }

    vector<MemorySnapshotSources::CacheRow> MemorySnapshotSources::collectCacheRows() const
    {
        vector<CacheRow> listRow;
        listRow.reserve( _listCacheStats.size() );
        for ( const CacheStatsSnapshot& stats : _listCacheStats )
        {
            CacheRow row{};
            row._name            = stats._name;
            row._hitCount        = stats._hitCount;
            row._missCount       = stats._missCount;
            row._clearCount      = stats._clearCount;
            row._itemCount       = stats._itemCount;
            row._bItemCountKnown = stats._bItemCountKnown;
            row._bCounted        = true;
            // 항목 수를 계수에 알리지 않는 캐시는 같은 이름의 에셋 캐시에게 묻는다(`CacheStatsSnapshot::_bItemCountKnown`).
            const AssetCacheBase* const* ppCache = row._bItemCountKnown ? nullptr : VectorUtil::findIf( _listAssetCache, [&row]( const AssetCacheBase* pCache )
            { return pCache != nullptr && row._name == pCache->getAssetTypeName(); } );
            if ( ppCache != nullptr )
            {
                row._itemCount       = static_cast<int64>( ( *ppCache )->getCachedCount() );
                row._bItemCountKnown = true;
            }
            listRow.push_back( std::move( row ) );
        }
        // 계수 칸이 없는 캐시도 줄을 낸다 — 세지 않는 캐시가 보고 · 시트에서 조용히 빠지지 않게.
        for ( const AssetCacheBase* pCache : _listAssetCache )
        {
            const utf8* pTypeName = pCache != nullptr ? pCache->getAssetTypeName() : nullptr;
            if ( pTypeName == nullptr || ContainerUtil::containsIf( listRow, [pTypeName]( const CacheRow& row )
            { return string_view{ row._name } == pTypeName; } ) )
                continue;
            CacheRow row{};
            row._name                 = pTypeName;
            row._itemCount            = static_cast<int64>( pCache->getCachedCount() );
            row._bItemCountKnown      = true;
            const utf8* const pReason = kAssetCacheField<UncountedReason>.read( *pCache );
            if ( pReason != nullptr )
                row._uncountedReason = pReason;
            listRow.push_back( std::move( row ) );
        }
        VectorUtil::sort( listRow, []( const CacheRow& lhs, const CacheRow& rhs )
        { return lhs._name < rhs._name; } );
        return listRow;
    }

    void MemorySnapshotSources::collectCaches( MemorySheet& outSheet ) const
    {
        using Internal = MemorySnapshotSourcesInternal;
        for ( const CacheRow& row : collectCacheRows() )
        {
            const uint64 itemCount = row._bItemCountKnown && row._itemCount > 0 ? static_cast<uint64>( row._itemCount ) : 0;
            outSheet._listRow.push_back(
                MemorySheet::Row{
                    { Internal::makeTextCell( row._name ), Internal::makeNumberCell( itemCount ), Internal::makeNumberCell( row._hitCount ), Internal::makeNumberCell( row._missCount ), Internal::makeNumberCell( row._clearCount ) }
            } );
        }
    }

    MemorySnapshot MemorySnapshotSources::captureLocal( const MemorySnapshotPolicy& policy )
    {
        return collectEngineSources( policy._allocationSiteLimit ).collect( MemorySnapshot::makeTimeLabel(), "local" );
    }

    MemorySnapshotSources MemorySnapshotSources::collectEngineSources( uint32 allocationSiteLimit )
    {
        MemorySnapshotSources sources{};
        sources._pProfiler           = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        sources._allocationSiteLimit = allocationSiteLimit;
        CacheStats::collect( sources._listCacheStats );
        const AssetManager* pAssets = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        if ( pAssets != nullptr )
        {
            for ( AssetCacheBase* pCache : pAssets->getCacheRegistry().getAllAssetCache() )
            {
                sources._listAssetCache.push_back( pCache );
            }
        }
        const SceneSubsystem* pScenes = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();
        if ( pScenes != nullptr )
        {
            vector<Scene*> listScene;
            pScenes->collectAllScenes( listScene );
            for ( const Scene* pScene : listScene )
            {
                if ( pScene != nullptr && pScene->getObjectManager() != nullptr )
                    sources._listObjectManager.push_back( pScene->getObjectManager() );
            }
        }
        MemorySnapshotSourceRegistration::fillAll( sources ); // 구성마다 다른 원천(클라이언트의 GPU 자원)은 그 구성의 파일이 등록한다
        return sources;
    }

    SW_DEFINE_REGISTRY( MemorySnapshotSourceRegistration::getEntries, RegistrationList<const MemorySnapshotSourceRegistration>, RegistrationOrder::Insertion )

    void MemorySnapshotSourceRegistration::fillAll( MemorySnapshotSources& inoutSources )
    {
        const RegistrationList<const MemorySnapshotSourceRegistration>& registrations = getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            registrations.getAt( index )->_pFunction( inoutSources );
        }
    }
} // namespace sw
