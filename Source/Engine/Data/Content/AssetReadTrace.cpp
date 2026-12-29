#include "pch.h"

#include "Engine/Data/Content/AssetReadTrace.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/FatalFormat.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"

namespace sw
{
    namespace
    {
        struct AssetReadTraceInternal
        {
            inline static thread_local AssetReadTrace* t_pCurrent{ nullptr };

            /** @brief 지금의 읽기 문맥 번호입니다(`AssetPaths::getReadContextRevision`). 경로 서비스가 없는 호스트(엔진 범위 없이 도는 도구)는 없음이다. */
            [[nodiscard]] static optional<uint64> findReadContextRevision()
            {
                const AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
                return pAssetPaths != nullptr ? optional<uint64>{ pAssetPaths->getReadContextRevision() } : nullopt;
            }

            /** @brief 나열 결과의 해시입니다(기록과 대조가 같은 함수를 쓴다). */
            static uint64 computeListingHash( ReadResult listing, const vector<AssetID>& listID )
            {
                Hasher hasher;
                hasher.add( listing ).add( static_cast<uint32>( listID.size() ) );
                for ( const AssetID& id : listID )
                {
                    hasher.add( id.str(), TextCase::Exact );
                }
                return hasher.finish();
            }
        };
    } // namespace

    AssetReadDigest::AssetReadDigest()
        : _listEntry{}
        , _listContextKey{}
        , _readContextRevision{}
        , _bComplete{ SW_FALSE }
    {
    }

    bool AssetReadDigest::isCurrent() const
    {
        if ( _bComplete == SW_FALSE || _listEntry.empty() )
            return false;
        // 물은 태그 · 층이 바뀌면 같은 파일이 다른 결과가 된다 — 어느 줄이 물었는지 따지지 않고 낡은 것으로 본다.
        // 묻지 않은 읽기는 아래 줄 대조가 전부다(경로 교체는 `AssetIO` 가 지금 표로 다시 푼다).
        if ( _listContextKey.empty() == false )
        {
            const AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
            if ( ( pAssetPaths != nullptr ) != _readContextRevision.has_value() )
                return false;
            const auto isChanged = [this, pAssetPaths]( const string& key )
            { return pAssetPaths->isReadContextChanged( key, *_readContextRevision ); };
            if ( pAssetPaths != nullptr && ContainerUtil::containsIf( _listContextKey, isChanged ) )
                return false;
        }
        for ( const Entry& entry : _listEntry )
        {
            const AssetID id{ entry._source };
            switch ( entry._type )
            {
                case AssetReadType::Content:
                {
                    const optional<uint64> contentHash = AssetIO::findContentHash( id );
                    if ( contentHash.has_value() == false || *contentHash != entry._hash )
                        return false;
                    break;
                }
                case AssetReadType::Missing:
                {
                    if ( AssetIO::hasAsset( id ) )
                        return false;
                    break;
                }
                case AssetReadType::Present:
                {
                    if ( AssetIO::hasAsset( id ) == false )
                        return false;
                    break;
                }
                case AssetReadType::Listing:
                {
                    vector<AssetID>  listID;
                    const ReadResult listing = AssetIO::collectAssets( id, entry._extension, listID );
                    if ( AssetReadTraceInternal::computeListingHash( listing, listID ) != entry._hash )
                        return false;
                    break;
                }
            }
        }
        return true;
    }

    AssetReadTrace::AssetReadTrace()
        : _digest{}
        , _mapKeyToIndex{}
        , _pOuter{ AssetReadTraceInternal::t_pCurrent }
    {
        _digest._readContextRevision       = AssetReadTraceInternal::findReadContextRevision();
        _digest._bComplete                 = SW_TRUE;
        AssetReadTraceInternal::t_pCurrent = this;
    }

    AssetReadTrace::~AssetReadTrace()
    {
        // 사슬이 죽은 기록을 가리키면 뒤의 읽기가 해제된 메모리에 적는다 — 모든 구성에서 멈춘다(`CookJob` 과 같다).
        if ( AssetReadTraceInternal::t_pCurrent != this )
            FatalFormat::reportFatalError( "AssetReadTrace destroyed out of order or on another thread - the thread's trace chain would point at a dead trace" );
        AssetReadTraceInternal::t_pCurrent = _pOuter;
    }

    bool AssetReadTrace::isRecording()
    {
        return AssetReadTraceInternal::t_pCurrent != nullptr;
    }

    void AssetReadTrace::recordContent( const AssetID& id, uint64 contentHash )
    {
        AssetReadTrace* const pTrace = AssetReadTraceInternal::t_pCurrent;
        if ( pTrace == nullptr )
            return;
        AssetReadDigest::Entry entry;
        entry._source = id.str();
        entry._hash   = contentHash;
        entry._type   = AssetReadType::Content;
        pTrace->addEntry( entry );
    }

    void AssetReadTrace::recordPresence( const AssetID& id, bool bFound )
    {
        AssetReadTrace* const pTrace = AssetReadTraceInternal::t_pCurrent;
        if ( pTrace == nullptr )
            return;
        AssetReadDigest::Entry entry;
        entry._source = id.str();
        entry._type   = bFound ? AssetReadType::Present : AssetReadType::Missing;
        pTrace->addEntry( entry );
    }

    void AssetReadTrace::recordListing( const AssetID& folderID, string_view extension, ReadResult listing, const vector<AssetID>& listID )
    {
        AssetReadTrace* const pTrace = AssetReadTraceInternal::t_pCurrent;
        if ( pTrace == nullptr )
            return;
        AssetReadDigest::Entry entry;
        entry._source    = folderID.str();
        entry._extension = string( extension );
        entry._hash      = AssetReadTraceInternal::computeListingHash( listing, listID );
        entry._type      = AssetReadType::Listing;
        pTrace->addEntry( entry );
    }

    void AssetReadTrace::recordUntracked()
    {
        for ( AssetReadTrace* pTrace = AssetReadTraceInternal::t_pCurrent; pTrace != nullptr; pTrace = pTrace->_pOuter )
        {
            pTrace->_digest._bComplete = SW_FALSE;
        }
    }

    void AssetReadTrace::recordContextRead( string_view key )
    {
        for ( AssetReadTrace* pTrace = AssetReadTraceInternal::t_pCurrent; pTrace != nullptr; pTrace = pTrace->_pOuter )
        {
            VectorUtil::addUnique( pTrace->_digest._listContextKey, string( key ) );
        }
    }

    void AssetReadTrace::replay( const AssetReadDigest& digest )
    {
        AssetReadTrace* const pTrace = AssetReadTraceInternal::t_pCurrent;
        if ( pTrace == nullptr )
            return;
        if ( digest._bComplete == SW_FALSE )
            recordUntracked();
        for ( const string& key : digest._listContextKey )
        {
            recordContextRead( key );
        }
        for ( const AssetReadDigest::Entry& entry : digest._listEntry )
        {
            pTrace->addEntry( entry );
        }
    }

    void AssetReadTrace::addEntry( const AssetReadDigest::Entry& entry )
    {
        // 나열과 에셋 하나는 같은 id 여도 다른 줄이다. 에셋 하나의 세 종류(읽음 · 없음 · 있음)는 한 줄을 나눠 쓴다.
        string key{ entry._type == AssetReadType::Listing ? "listing|" : "asset|" };
        key.append( entry._source ).append( "|" ).append( entry._extension );
        for ( AssetReadTrace* pTrace = this; pTrace != nullptr; pTrace = pTrace->_pOuter )
        {
            vector<AssetReadDigest::Entry>& listEntry = pTrace->_digest._listEntry;
            const auto [it, bInserted]                = pTrace->_mapKeyToIndex.try_emplace( key, static_cast<uint32>( listEntry.size() ) );
            if ( bInserted )
            {
                listEntry.push_back( entry );
                continue;
            }
            AssetReadDigest::Entry& known = listEntry[it->second];
            // 있는지 본 뒤에 읽으면 내용 줄이 이긴다(내용이 같으면 있음도 같다). 그 밖에 종류나 해시가 다르면 읽는 사이에 바뀐 것이다.
            const bool bPresenceThenContent = known._type == AssetReadType::Present && entry._type == AssetReadType::Content;
            const bool bContentThenPresence = known._type == AssetReadType::Content && entry._type == AssetReadType::Present;
            const bool bSame                = known._type == entry._type && known._hash == entry._hash;
            if ( bPresenceThenContent )
                known = entry;
            else if ( bContentThenPresence == false && bSame == false )
                pTrace->_digest._bComplete = SW_FALSE;
        }
    }
} // namespace sw
