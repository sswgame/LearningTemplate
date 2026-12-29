#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetRemap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetReadRemapHook.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 교체 표의 줄 하나(`<Remap id when to>`)의 속성 스키마입니다. */
    REFLECT()
    struct AssetRemapEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id; ///< 바꿀 에셋 id
        PROPERTY( Required )
        string _when; ///< 에셋 조건 식(`AssetTags::compileTest`)
        PROPERTY( Required )
        string _to; ///< 조건이 참이면 읽을 에셋 id
    };

    namespace
    {
        struct AssetRemapInternal
        {
            static constexpr const utf8* kRemapElement = "Remap";

            /** @brief 표의 줄 하나입니다. */
            struct Entry
            {
                string             _assetID; ///< 바꿀 에셋 id
                string             _target;  ///< 조건이 참이면 읽을 에셋 id
                AssetTags::TagTest _test;    ///< 컴파일한 `when`
            };

            /** @brief 표 전체입니다(`AssetRemapTableSubsystem` 이 든다). */
            struct State
            {
                mutex          _mutex{};
                vector<Entry>  _listEntry{};
                atomic<uint32> _entryCount{ 0 }; ///< 표가 비었는지 잠금 없이 묻는다 — 모든 에셋 읽기가 지나는 자리다
            };
        };
    } // namespace

    /**
     * @class AssetRemapTableSubsystem
     * @brief 지금 읽은 경로 교체 표입니다(엔진 서비스 서브시스템 — 예전 함수 정적은 엔진을 다시 세워도 앞 엔진의 표가 남았다). `AssetRemap` 의 정적 창구가 이것을 쓴다.
     */
    class AssetRemapTableSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "AssetRemapTableSubsystem", MemoryTag::Asset );

        AssetRemapTableSubsystem()
            : _state{}
            , _readRemapHook{ &AssetRemap::tryResolve }
        {
        }

        /** @brief 든 표입니다. */
        AssetRemapInternal::State& getState() { return _state; }
        /** @brief 에셋 입구가 찾는 교체 함수입니다(공장이 칸에 건다). */
        AssetReadRemapHook& getReadRemapHook() { return _readRemapHook; }

        /**
         * @brief 표를 @p listEntry 로 바꾸고, 옛 표와 새 표에 줄이 있는 id 를 다시 읽기 기록에 알립니다.
         * @details 이미 읽은 에셋은 옛 표로 고른 파일을 쥐고 있다. 알리지 않으면 표를 바꿔도 캐시가 옛 파일을 든다(층 · 태그 변경과 같은 길).
         */
        void replaceEntries( vector<AssetRemapInternal::Entry> listEntry )
        {
            vector<string> listChangedID;
            {
                scoped_lock<mutex> lock{ _state._mutex };
                for ( const AssetRemapInternal::Entry& entry : _state._listEntry )
                {
                    VectorUtil::addUnique( listChangedID, entry._assetID );
                }
                for ( const AssetRemapInternal::Entry& entry : listEntry )
                {
                    VectorUtil::addUnique( listChangedID, entry._assetID );
                }
                _state._listEntry = std::move( listEntry );
                _state._entryCount.store( static_cast<uint32>( _state._listEntry.size() ) );
            }
            if ( listChangedID.empty() == false )
                engine::EngineScopeUtil::getSubsystem<AssetComposition>().notifyRemapChanged( listChangedID );
        }

    private:
        AssetRemapInternal::State _state;
        AssetReadRemapHook        _readRemapHook;

        SW_SUBSYSTEM_SLOT( AssetRemapTableSubsystem, Required, HostOnly );
    };

    bool AssetRemap::loadFromDetachedText( string_view text, string_view sourceName )
    {
        using Internal = AssetRemapInternal;
        XMLDocument doc;
        if ( doc.parse( text, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "AssetRemap.NotXML", "Asset remap table '%#' could not be parsed: %#", sourceName, doc.getLastError() );
            return false;
        }
        const XMLNode root = doc.getRoot( kRootElement );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "AssetRemap.WrongRoot", "Asset remap table '%#' has no <%#> root", sourceName, kRootElement );
            return false;
        }
        vector<Internal::Entry> listEntry;
        for ( const XMLNode node : root.children() )
        {
            if ( StringUtil::isNullOrEmpty( node.getName() ) )
                continue;
            if ( string_view( node.getName() ) != Internal::kRemapElement )
            {
                SW_LOG_ERROR_ID( "AssetRemap.UnknownElement", "Asset remap table '%#': <%#> is not <%#>", sourceName, node.getName(), Internal::kRemapElement );
                return false;
            }
            auto [def, bRead] = XMLFields::readPropertiesAndReport<AssetRemapEntryDef>( node, sourceName );
            if ( bRead == false )
                return false;
            if ( def._id.empty() || def._to.empty() )
            {
                SW_LOG_ERROR_ID( "AssetRemap.MissingField", "Asset remap table '%#': a <%#> needs a non-empty id and to", sourceName, Internal::kRemapElement );
                return false;
            }
            if ( def._id == def._to )
            {
                SW_LOG_ERROR_ID( "AssetRemap.SelfRemap", "Asset remap table '%#': '%#' is remapped to itself", sourceName, def._id );
                return false;
            }
            Internal::Entry entry;
            if ( AssetTags::compileTest( def._when, sourceName, entry._test ) == false )
                return false;
            entry._assetID = std::move( def._id );
            entry._target  = std::move( def._to );
            listEntry.push_back( std::move( entry ) );
        }
        for ( const Internal::Entry& entry : listEntry )
        {
            if ( VectorUtil::findBy<&Internal::Entry::_assetID>( listEntry, entry._target ) != nullptr )
            {
                SW_LOG_ERROR_ID( "AssetRemap.Chained", "Asset remap table '%#': '%#' is remapped to '%#', which is remapped again - remap to the final file", sourceName, entry._assetID,
                                 entry._target );
                return false;
            }
        }
        engine::EngineScopeUtil::getSubsystem<AssetRemapTableSubsystem>().replaceEntries( std::move( listEntry ) );
        return true;
    }

    bool AssetRemap::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAssetOrLog( assetID, "에셋 재매핑 표", text ) == false )
            return false;
        return loadFromDetachedText( text, assetID.view() );
    }

    void AssetRemap::clear()
    {
        engine::EngineScopeUtil::getSubsystem<AssetRemapTableSubsystem>().replaceEntries( {} );
    }

    bool AssetRemap::tryResolve( string_view assetID, string& outAssetID )
    {
        // 모든 파일 읽기가 지난다 — 엔진이 서기 전(설정 · 기동 파일)에는 교체 표도 없다(표는 엔진의 팩 설정이 읽는다).
        AssetRemapTableSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<AssetRemapTableSubsystem>();
        if ( pTable == nullptr || pTable->getState()._entryCount.load() == 0 )
            return false;
        AssetRemapInternal::State&             state          = pTable->getState();
        const AssetComposition::ReadGeneration readGeneration = engine::EngineScopeUtil::getSubsystem<AssetComposition>().beginRead(); // 태그 · 표를 보기 전에 잡는다
        const AssetTagSet                      tags           = engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
        vector<string>                         listLoadTag;
        bool                                   bRemapped = false;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ state._mutex };
            for ( const AssetRemapInternal::Entry& entry : state._listEntry )
            {
                if ( entry._assetID != assetID )
                    continue;
                listLoadTag.insert( listLoadTag.end(), entry._test._listLoadTag.begin(), entry._test._listLoadTag.end() );
                if ( entry._test.evaluate( tags ) )
                {
                    outAssetID = entry._target;
                    bRemapped  = true;
                    break;
                }
            }
        }
        if ( listLoadTag.empty() == false )
            engine::EngineScopeUtil::getSubsystem<AssetComposition>().recordRemap( readGeneration, assetID, listLoadTag );
        return bRemapped;
    }

    // 경로 교체 표 — 팩 설정(`PackEngineSettingsSubsystem`)이 채우고 파일 읽기(`AssetIO`)가 교체 함수 칸으로 묻는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetRemapTableSubsystem );
    SW_ENGINE_SUBSYSTEM( AssetRemapTableSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        AssetRemapTableSubsystem& table = scope.emplaceSubsystem<AssetRemapTableSubsystem>();
        (void)scope.exposeMember( table, table.getReadRemapHook() ); // 새 범위라 겹치지 않는다
    } );

    // 위 공장이 건 교체 함수의 칸이다. 콘텐츠 층의 에셋 입구가 이 층을 include 하지 않고 찾는다(`AssetReadRemapHook.h`).
    SW_ENGINE_SUBSYSTEM_SLOT( AssetReadRemapHook );
} // namespace sw

#include "AssetRemap.cpp.gen.inl"
