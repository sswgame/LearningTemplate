#include "pch.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

namespace sw
{
    namespace
    {
        struct AssetIndexInternal
        {
            /** @brief 한 층 안에 GUID · 경로(대소문자 무시) · 대체 줄의 옛 GUID 가 겹치지 않고 자기 자신으로 가는 대체 줄이 없으면 빈 결과, 아니면 그 까닭입니다. */
            [[nodiscard]] static expected<void> validateLayer( const AssetIndexLayer& layer )
            {
                unordered_set<AssetGUID>  uniqueGUID;
                unordered_set<AssetIDKey> uniquePath;
                for ( const AssetIndexEntry& entry : layer._listEntry )
                {
                    if ( uniqueGUID.insert( entry._guid ).second == false )
                        return unexpected( Error{ Error::Type::AlreadyExists, "two assets of one index layer carry the same GUID", entry._assetID } );
                    if ( entry._assetID.empty() || uniquePath.insert( AssetIDKey( entry._assetID ) ).second == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "an index layer has an empty or repeated asset id", entry._assetID } );
                }
                // 같은 옛 GUID 의 두 줄을 합치기(`insert_or_assign`)에 맡기면 뒤 줄이 조용히 이긴다.
                unordered_set<AssetGUID> uniqueFrom;
                for ( const AssetIdentityRedirect& redirect : layer._listRedirect )
                {
                    if ( redirect._from == redirect._to )
                        return unexpected( Error{ Error::Type::InvalidArgument, "an identity redirect of one index layer points at itself", redirect._from.toString() } );
                    if ( uniqueFrom.insert( redirect._from ).second == false )
                        return unexpected( Error{ Error::Type::AlreadyExists, "two identity redirects of one index layer start at the same GUID", redirect._from.toString() } );
                }
                return {};
            }
        };
    } // namespace

    /**
     * @class AssetIndexSubsystem
     * @brief 프로세스의 색인입니다(엔진 서비스 서브시스템). `AssetIndex` 의 정적 창구가 이것을 쓴다.
     * @details 기동 · 마운트 때 한 번 바꾸고 모든 참조 읽기가 묻는다 — 읽기가 많아 공유 잠금이다.
     */
    class AssetIndexSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "AssetIndexSubsystem", MemoryTag::Asset );

        AssetIndexSubsystem()
            : _index{}
        {
        }

        void shutdownSubsystem() override { (void)replace( AssetIndex{} ); }

        AssetIndex replace( AssetIndex index )
        {
            ScopedLock<shared_mutex> lock{ _mutex };
            std::swap( _index, index );
            return index;
        }
        optional<string> findPath( const AssetGUID& guid ) const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            return _index.findPath( guid );
        }
        optional<AssetGUID> findGUID( string_view assetID ) const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            return _index.findGUID( assetID );
        }
        /** @brief 다시 지은 @p index 에 지금 표의 편집 줄을 다시 적어 걸고 있던 표를 돌려줍니다(`AssetIndex::installRebuilt`). */
        AssetIndex replaceRebuilt( AssetIndex index )
        {
            ScopedLock<shared_mutex> lock{ _mutex };
            index.replayRecords( _index );
            std::swap( _index, index );
            return index;
        }
        void assign( const AssetGUID& guid, string_view assetID )
        {
            ScopedLock<shared_mutex> lock{ _mutex };
            _index.assignAndRecord( guid, assetID );
        }
        /** @brief 옮겼으면 빈 결과, 옛 경로가 색인에 없으면 `NotFound`, 새 경로를 다른 GUID 가 쓰면 `AlreadyExists` 입니다. 로그는 잠금 밖에서 부르는 쪽이 남긴다. */
        expected<void> move( string_view oldAssetID, string_view newAssetID )
        {
            ScopedLock<shared_mutex>  lock{ _mutex };
            const optional<AssetGUID> guid = _index.findGUID( oldAssetID );
            if ( guid.has_value() == false )
                return unexpected( Error{ Error::Type::NotFound, "the old asset id is not in the index", oldAssetID } );
            // `assign` 은 자리를 쓰던 다른 GUID 를 지운다. 옮기기가 그 규칙을 타면 그 에셋을 가리키던 GUID 참조가 모두 풀리지 않는다.
            const optional<AssetGUID> occupant = _index.findGUID( newAssetID );
            if ( occupant.has_value() && *occupant != *guid )
                return unexpected( Error{ Error::Type::AlreadyExists, "another asset already has the new asset id", newAssetID } );
            _index.assignAndRecord( *guid, newAssetID );
            return {};
        }

    private:
        mutable shared_mutex _mutex;
        AssetIndex _index    SW_GUARDED_BY( _mutex );

        SW_SUBSYSTEM_SLOT( AssetIndexSubsystem, Required, HostOnly );
    };

    expected<AssetIndex> AssetIndex::merge( const vector<AssetIndexLayer>& listLayer )
    {
        AssetIndex merged;
        for ( const AssetIndexLayer& layer : listLayer )
        {
            const expected<void> checked = AssetIndexInternal::validateLayer( layer );
            if ( checked.has_value() == false )
            {
                fixed_string<constant::buffer::kMax512> detail;
                formatstring( detail, "%#: %#", layer._sourceName, checked.error().detail() );
                return unexpected( Error{ checked.error().type(), checked.error().messageText(), detail } );
            }
            for ( const AssetIndexEntry& entry : layer._listEntry )
            {
                merged.assign( entry._guid, entry._assetID );
            }
            for ( const AssetIdentityRedirect& redirect : layer._listRedirect )
            {
                merged._mapRedirect.insert_or_assign( redirect._from, redirect._to );
            }
        }
        // 사슬(A→B, B→C)을 끝(A→C)으로 접는다 — 두 번 합친 에셋의 첫 GUID 도 한 번에 풀린다.
        unordered_map<AssetGUID, AssetGUID> mapCollapsed;
        for ( const auto& [from, firstTo] : merged._mapRedirect )
        {
            AssetGUID target = firstTo;
            size_t    steps  = 0;
            for ( auto it = merged._mapRedirect.find( target ); it != merged._mapRedirect.end(); it = merged._mapRedirect.find( target ) )
            {
                target = it->second;
                if ( ++steps > merged._mapRedirect.size() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "asset identity redirects loop", from.toString() } );
            }
            mapCollapsed.emplace( from, target );
        }
        merged._mapRedirect = std::move( mapCollapsed );
        return merged;
    }

    void AssetIndex::assign( const AssetGUID& guid, string_view assetID )
    {
        const AssetIDKey key{ assetID };
        // 이 GUID 의 옛 자리를 비운다 — 옮긴 에셋의 옛 경로로 찾으면 없어야 한다.
        const auto oldPath = _mapGUIDToPath.find( guid );
        if ( oldPath != _mapGUIDToPath.end() )
            _mapPathToGUID.erase( AssetIDKey( oldPath->second ) );
        // 이 자리를 쓰던 다른 GUID 는 풀리지 않게 한다 — 그 파일은 이제 이 에셋이다.
        const auto previousOwner = _mapPathToGUID.find( key );
        if ( previousOwner != _mapPathToGUID.end() && previousOwner->second != guid )
            _mapGUIDToPath.erase( previousOwner->second );
        _mapGUIDToPath[guid] = string( assetID );
        _mapPathToGUID.erase( key );
        _mapPathToGUID.emplace( key, guid );
    }

    void AssetIndex::assignAndRecord( const AssetGUID& guid, string_view assetID )
    {
        const auto current = _mapGUIDToPath.find( guid );
        if ( current != _mapGUIDToPath.end() && string_view{ current->second } == assetID )
            return;
        assign( guid, assetID );
        _listRecorded.push_back( AssetIndexEntry{ guid, string( assetID ) } );
    }

    void AssetIndex::replayRecords( AssetIndex& previous )
    {
        for ( const AssetIndexEntry& entry : previous._listRecorded )
        {
            assign( entry._guid, entry._assetID );
        }
        _listRecorded = std::move( previous._listRecorded );
        previous._listRecorded.clear();
    }

    optional<string> AssetIndex::findPath( const AssetGUID& guid ) const
    {
        auto found = _mapGUIDToPath.find( guid );
        if ( found == _mapGUIDToPath.end() )
        {
            const auto redirect = _mapRedirect.find( guid );
            if ( redirect != _mapRedirect.end() )
                found = _mapGUIDToPath.find( redirect->second );
        }
        if ( found == _mapGUIDToPath.end() )
            return nullopt;
        return found->second;
    }

    optional<AssetGUID> AssetIndex::findGUID( string_view assetID ) const
    {
        const auto found = _mapPathToGUID.find( AssetIDKey( assetID ) );
        if ( found == _mapPathToGUID.end() )
            return nullopt;
        return found->second;
    }

    AssetIndex AssetIndex::install( AssetIndex index )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetIndexSubsystem>().replace( std::move( index ) );
    }

    AssetIndex AssetIndex::installRebuilt( AssetIndex index )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetIndexSubsystem>().replaceRebuilt( std::move( index ) );
    }

    void AssetIndex::record( const AssetGUID& guid, string_view assetID )
    {
        AssetIndexSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<AssetIndexSubsystem>();
        if ( pTable != nullptr )
            pTable->assign( guid, assetID );
    }

    bool AssetIndex::move( string_view oldAssetID, string_view newAssetID )
    {
        AssetIndexSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<AssetIndexSubsystem>();
        if ( pTable == nullptr )
            return false;
        const expected<void> moved = pTable->move( oldAssetID, newAssetID );
        if ( moved.has_value() )
            return true;
        if ( moved.error().type() == Error::Type::AlreadyExists )
            SW_LOG_ERROR_ID( "AssetIndex.MoveOntoOtherAsset", "Cannot move '%#' to '%#' in the asset index - another asset already has that id", oldAssetID, newAssetID );
        return false;
    }

    optional<string> AssetIndex::resolve( const AssetGUID& guid )
    {
        // 엔진이 서기 전(설정 · 기동 파일)과 엔진 없이 도는 도구에는 표가 없다.
        const AssetIndexSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<AssetIndexSubsystem>();
        if ( pTable == nullptr )
            return nullopt;
        return pTable->findPath( guid );
    }

    optional<AssetGUID> AssetIndex::resolveGUID( string_view assetID )
    {
        const AssetIndexSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<AssetIndexSubsystem>();
        if ( pTable == nullptr )
            return nullopt;
        return pTable->findGUID( assetID );
    }

    string AssetIndex::makeReferenceText( const AssetGUID& guid )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "%#%#", kReferencePrefix, guid.toString() );
        return builder.toString();
    }

    bool AssetIndex::isReferenceText( string_view text )
    {
        return StringUtil::startsWith( text, kReferencePrefix );
    }

    optional<AssetGUID> AssetIndex::parseReferenceText( string_view text )
    {
        if ( isReferenceText( text ) == false )
            return nullopt;
        return AssetGUID::tryParse( text.substr( kReferencePrefix.size() ) );
    }

    expected<AssetReferenceTarget> AssetIndex::readReferenceText( string_view text )
    {
        const string_view    trimmed = StringUtil::trim( text );
        AssetReferenceTarget target;
        if ( isReferenceText( trimmed ) == false )
        {
            target._path = string{ trimmed };
            if ( trimmed.empty() == false )
                target._guid = resolveGUID( trimmed );
            return target;
        }
        target._guid = parseReferenceText( trimmed );
        if ( target._guid.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "not a GUID reference (guid: and 32 lowercase hex digits)", trimmed } );
        optional<string> resolved = resolve( *target._guid );
        if ( resolved.has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "not in the asset index - the asset was deleted or the index is not installed", trimmed } );
        target._path                      = std::move( *resolved );
        const optional<AssetGUID> current = resolveGUID( target._path );
        if ( current.has_value() )
            target._guid = current; // 정체성 대체로 풀렸으면 남은 쪽의 GUID 다 — 다시 저장하면 그것이 적힌다
        return target;
    }

    string AssetIndex::toCurrentPath( string_view text )
    {
        expected<AssetReferenceTarget> target = readReferenceText( text );
        return target.has_value() ? std::move( target->_path ) : string{ text };
    }

    string_view AssetIndex::takeReferenceToken( string_view text )
    {
        size_t end = kReferencePrefix.size();
        while ( end < text.size() && AssetPaths::isAssetIDChar( text[end] ) )
        {
            ++end;
        }
        return text.substr( 0, end );
    }

    expected<string> AssetIndex::expandReferenceTexts( string_view text )
    {
        string expanded;
        size_t copiedEnd = 0;
        for ( size_t found = text.find( kReferencePrefix ); found != string_view::npos; found = text.find( kReferencePrefix, found + kReferencePrefix.size() ) )
        {
            // 참조는 글자 경계에서만 시작한다 — 다른 낱말의 꼬리(`myguid:…`)를 참조로 읽지 않는다.
            if ( found > 0 && AssetPaths::isAssetIDChar( text[found - 1] ) )
                continue;
            const string_view                    reference = takeReferenceToken( text.substr( found ) );
            const expected<AssetReferenceTarget> target    = readReferenceText( reference );
            if ( target.has_value() == false )
                return unexpected( target.error() );
            expanded.append( text.substr( copiedEnd, found - copiedEnd ) ).append( target->_path );
            copiedEnd = found + reference.size();
        }
        expanded.append( text.substr( copiedEnd ) );
        return expanded;
    }

    string AssetIndex::makeReferenceText( string_view path, const optional<AssetGUID>& guid )
    {
        return guid.has_value() ? makeReferenceText( *guid ) : string{ path };
    }

    string AssetIndex::makeIndexedReferenceText( string_view path )
    {
        return makeReferenceText( path, resolveGUID( path ) );
    }

    string AssetIndex::toCacheKey( string_view path )
    {
        if ( isReferenceText( path ) == false )
            return PathUtil::normalizePath( path ).str();
        return PathUtil::normalizePath( toCurrentPath( path ) ).str(); // 풀리지 않는 글은 그 글의 칸이다 — 읽기가 "없음" 을 낸다
    }

    // GUID ↔ 에셋 id 색인 — 에셋 매니저가 마운트 때 채우고(`AssetManager::mountContent`) 참조 읽기(`AssetRefBase`)가 묻는다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetIndexSubsystem );
    SW_ENGINE_SUBSYSTEM( AssetIndexSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
