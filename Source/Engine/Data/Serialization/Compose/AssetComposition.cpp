#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetComposition.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/PathUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

namespace sw
{
    struct AssetComposition::State
    {
        /** @brief 에셋 하나의 기록입니다. */
        struct AssetCompositionRecord
        {
            vector<string> _listLoadTag;  ///< 결과가 기댄 로드 축 태그
            uint64         _hash;         ///< 합성 결과의 해시(대조)
            uint64         _revision;     ///< 결과가 마지막으로 바뀐 번호(`collectTagDependentChanges`)
            uint8          _bLayered : 1; ///< 덮어쓰기 층 파일을 얹었다

            AssetCompositionRecord()
                : _listLoadTag{}
                , _hash{ 0 }
                , _revision{ 0 }
                , _bLayered{ SW_FALSE }
            {
            }

            /**
             * @brief 플레이어끼리 달라지면 안 되는데 달라질 수 있는 합성이면 true 입니다(접속 대조에 올린다).
             * @details 품질 · 언어(`AssetTagScope::PerClient`)에만 기댄 합성은 뺀다 — 머티리얼이 품질 조건을 쓴다고 그래픽 설정이 다른 손님을 끊으면 안 된다.
             */
            [[nodiscard]] bool isComparedBetweenPeers() const
            {
                if ( _bLayered == SW_TRUE )
                    return true;
                return ContainerUtil::containsIf( _listLoadTag, []( const string& tag )
                {
                    const AssetTagAxis* pAxis = AssetTags::findAxisOfTag( tag );
                    return pAxis == nullptr || pAxis->_scope == AssetTagScope::Shared;
                } );
            }
        };

        mutex                                         _mutex{};
        vector<string>                                _listLayerRoot{};
        unordered_map<string, AssetCompositionRecord> _mapRecord{};     ///< 에셋 id 로 합성한 에셋 모두
        unordered_map<string, vector<string>>         _mapRemapTag{};   ///< 경로 교체가 물은 로드 축 태그(`recordRemap`)
        unordered_map<string, vector<string>>         _mapVariantTag{}; ///< 바꿔 끼운 태그로 합친 변형이 물은 로드 축 태그(`recordVariant`)
        vector<string>                                _listPendingReload{};
        uint64                                        _revision{ 0 };         ///< 기록의 결과가 바뀔 때마다 는다
        uint64                                        _generation{ 0 };       ///< 태그 · 층 · 교체 표 변경 알림마다 는다(`AssetReadGeneration`)
        optional<uint32>                              _inheritanceMaxDepth{}; ///< 데이터 상속 깊이 상한 사본(`setInheritanceMaxDepth`)
        shared_ptr<const AssetIdentityRules>          _pIdentityRules{};      ///< 저장이 쓰는 정체성 규칙(`setIdentityRules`). 비면 쓰지 않는다
    };

    namespace
    {
        struct AssetCompositionInternal
        {
            /** @brief @p assetID 를 다시 읽을 목록에 올립니다(잠금 안에서 부른다). */
            static void addPending( AssetComposition::State& state, const string& assetID )
            {
                VectorUtil::addUnique( state._listPendingReload, assetID );
            }

            /**
             * @brief 읽기 문맥의 키 @p keys 가 바뀌었음을 에셋 입구 쪽에 올립니다(`AssetPaths::markReadContextChanged`). 태그 · 층 변경 알림이 잠금 밖에서 부른다.
             * @details 읽어 둔 결과를 든 쪽(입력 맵 · 오디오 이벤트 · 쥐어 둔 카탈로그)은 캐시 레지스트리에 없어 다시 읽을 목록이 닿지 않는다. 그쪽은 물은 키가 바뀌었는지로 낡음을 안다(`AssetReadDigest`).
             *          경로 교체는 올리지 않는다 — 지문 대조가 읽기 입구를 다시 지나며 지금 표로 푼다. 엔진 범위 없이 도는 도구 · 제 기록을 따로 세운 테스트는 올릴 곳이 없다.
             */
            static void markReadContextChanged( const vector<string>& listKey )
            {
                AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
                if ( pAssetPaths != nullptr )
                    pAssetPaths->markReadContextChanged( listKey );
            }

            /**
             * @brief 읽기 도중에 변경 알림이 왔으면 @p assetID 를 다시 읽을 목록에 올립니다(잠금 안에서 부른다).
             * @details 어느 태그가 바뀌었는지는 보지 않는다. 그 시점에 읽고 있던 에셋만 한 번 더 읽으므로 비용이 작고, 층 변경은 새 층 파일이 있는지를 이 자리에서 알 수 없다.
             */
            static void addPendingIfStale( AssetComposition::State& state, uint64 readGeneration, const string& assetID )
            {
                if ( readGeneration != state._generation )
                    addPending( state, assetID );
            }

            /** @brief 경로 교체 · 변형이 물은 로드 축 태그를 @p pMapTag 표의 @p assetID 줄에 더합니다(태그가 바뀌면 다시 읽는다). */
            static void addLoadTags( AssetComposition::State& state, unordered_map<string, vector<string>> AssetComposition::State::* pMapTag, const uint64 readGeneration,
                                     const string_view assetID, const vector<string>& listLoadTag )
            {
                const string       key{ assetID };
                scoped_lock<mutex> lock{ state._mutex };
                vector<string>&    listTag = ( state.*pMapTag )[key];
                for ( const string& tag : listLoadTag )
                {
                    VectorUtil::addUnique( listTag, tag );
                }
                addPendingIfStale( state, readGeneration, key );
            }

            /** @brief 번호 @p inoutRevision 뒤에 바뀐 기록을 모읍니다. @p bVaryingOnly 면 로드 축 · 층에 기댄 것만입니다. */
            static void collectChanges( AssetComposition::State& state, uint64& inoutRevision, bool bVaryingOnly, vector<AssetDigestEntry>& outListEntry )
            {
                outListEntry.clear();
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    if ( state._revision == inoutRevision )
                        return; // 프레임마다 묻는 자리다 - 대개 여기서 끝난다
                    for ( const auto& [assetID, record] : state._mapRecord )
                    {
                        if ( record._revision <= inoutRevision )
                            continue;
                        if ( bVaryingOnly == false || record.isComparedBetweenPeers() )
                            outListEntry.push_back( AssetDigestEntry{ assetID, record._hash } );
                    }
                    inoutRevision = state._revision;
                }
                VectorUtil::sort( outListEntry, []( const AssetDigestEntry& lhs, const AssetDigestEntry& rhs )
                { return lhs._assetID < rhs._assetID; } );
            }
        };
    } // namespace

    AssetComposition::AssetComposition()
        : _pState{ sw::make_unique<State>() }
    {
    }

    AssetComposition::~AssetComposition() = default;

    bool AssetComposition::setLayers( const vector<string>& listRoot )
    {
        for ( size_t index = 0; index < listRoot.size(); ++index )
        {
            const string& root = listRoot[index];
            if ( StringUtil::trim( root ).empty() || StringUtil::endsWith( root, "/" ) )
            {
                SW_LOG_ERROR_ID( "AssetLayers.InvalidRoot", "Asset layer root '%#' is not an asset folder id (empty or ends with '/') - layers unchanged", root );
                return false;
            }
            for ( size_t other = 0; other < index; ++other )
            {
                if ( listRoot[other] == root )
                {
                    SW_LOG_ERROR_ID( "AssetLayers.DuplicateRoot", "Asset layer root '%#' is listed twice - layers unchanged", root );
                    return false;
                }
            }
        }
        vector<string> listTouched;
        {
            State&             state = *_pState;
            scoped_lock<mutex> lock{ state._mutex };
            if ( state._listLayerRoot == listRoot )
                return true;
            listTouched = state._listLayerRoot;
            for ( const string& root : listRoot )
            {
                VectorUtil::addUnique( listTouched, root );
            }
            state._listLayerRoot = listRoot;
        }
        notifyLayersChanged( listTouched );
        return true;
    }

    vector<string> AssetComposition::getLayers() const
    {
        AssetReadTrace::recordContextRead( AssetReadTrace::kLayerListKey ); // 층 목록을 본 읽기의 결과는 목록이 바뀌면 달라진다(새 뿌리의 층 파일은 기록에 없다)
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        return state._listLayerRoot;
    }

    void AssetComposition::setInheritanceMaxDepth( uint32 maxDepth )
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        state._inheritanceMaxDepth = maxDepth;
    }

    optional<uint32> AssetComposition::findInheritanceMaxDepth() const
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        return state._inheritanceMaxDepth;
    }

    void AssetComposition::setIdentityRules( const AssetIdentityRules& rules )
    {
        shared_ptr<const AssetIdentityRules> pRules = make_shared<AssetIdentityRules>( rules );
        State&                               state  = *_pState;
        scoped_lock<mutex>                   lock{ state._mutex };
        state._pIdentityRules = std::move( pRules );
    }

    bool AssetComposition::writeAssetText( const AbsolutePath& absPath, string_view text ) const
    {
        shared_ptr<const AssetIdentityRules> pRules;
        {
            State&             state = *_pState;
            scoped_lock<mutex> lock{ state._mutex };
            pRules = state._pIdentityRules;
        }
        if ( pRules == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetComposition.NoIdentityRules", "'%#' 를 저장하지 않습니다 - 에셋 정체성 규칙이 없습니다(소스 트리에서 뜬 엔진의 기동 뒤에만 저장한다)", absPath.str() );
            return false;
        }
        return pRules->writeAssetText( absPath, text ); // 잠금 밖이다 - 디스크 쓰기와 에셋 색인을 지난다
    }

    string AssetLayers::makeLayerAssetID( string_view root, string_view assetID )
    {
        return PathUtil::joinPath( root, assetID );
    }

    AssetReadGeneration AssetComposition::beginRead() const
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        return AssetReadGeneration{ state._generation };
    }

    void AssetComposition::record( AssetReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag, bool bLayered, string_view composedText )
    {
        State&             state = *_pState;
        const string       key{ assetID };
        const uint64       hash = Hash::compute( composedText, TextCase::Exact ); // 기대지 않은 합성도 든다 - 상대가 층을 얹어 읽은 표와 맞댄다(파싱에 견주면 값싸다)
        scoped_lock<mutex> lock{ state._mutex };
        const auto [itRecord, bInserted]      = state._mapRecord.try_emplace( key );
        State::AssetCompositionRecord& record = itRecord->second;
        if ( bInserted || record._hash != hash )
            record._revision = ++state._revision;
        record._listLoadTag = listLoadTag;
        record._hash        = hash;
        record._bLayered    = bLayered ? SW_TRUE : SW_FALSE;
        AssetCompositionInternal::addPendingIfStale( state, readGeneration._generation, key );
    }

    void AssetComposition::recordRemap( AssetReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag )
    {
        AssetCompositionInternal::addLoadTags( *_pState, &State::_mapRemapTag, readGeneration._generation, assetID, listLoadTag );
    }

    void AssetComposition::recordVariant( AssetReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag )
    {
        AssetCompositionInternal::addLoadTags( *_pState, &State::_mapVariantTag, readGeneration._generation, assetID, listLoadTag );
    }

    void AssetComposition::notifyTagsChanged( const vector<string>& listChangedTag )
    {
        State&     state      = *_pState;
        const auto isAffected = [&listChangedTag]( const vector<string>& listTag )
        {
            return ContainerUtil::containsIf( listTag, [&listChangedTag]( const string& tag )
            { return VectorUtil::contains( listChangedTag, tag ); } );
        };
        vector<string> listChangedKey = listChangedTag;
        listChangedKey.emplace_back( AssetReadTrace::kAllTagsKey );
        AssetCompositionInternal::markReadContextChanged( listChangedKey );
        scoped_lock<mutex> lock{ state._mutex };
        ++state._generation;
        for ( const auto& [assetID, record] : state._mapRecord )
        {
            if ( isAffected( record._listLoadTag ) )
                AssetCompositionInternal::addPending( state, assetID );
        }
        for ( const unordered_map<string, vector<string>>* pMapTag : { &state._mapRemapTag, &state._mapVariantTag } )
        {
            for ( const auto& [assetID, listTag] : *pMapTag )
            {
                if ( isAffected( listTag ) )
                    AssetCompositionInternal::addPending( state, assetID );
            }
        }
    }

    void AssetComposition::notifyLayersChanged( const vector<string>& listRoot )
    {
        AssetCompositionInternal::markReadContextChanged( { string{ AssetReadTrace::kLayerListKey } } );
        // 층 파일이 있는지는 잠금 밖에서 본다(파일 · 팩 색인을 읽는다). 후보는 에셋 id 로 합성한 적이 있는 것 — 읽지 않은 에셋은 다음 읽기가 새 층을 본다.
        vector<string> listCandidate;
        {
            State&             state = *_pState;
            scoped_lock<mutex> lock{ state._mutex };
            ++state._generation; // 이 뒤에 기록하는 읽기는 아래 후보에 없다 - 스스로 다시 읽을 목록에 오른다
            for ( const auto& [assetID, record] : state._mapRecord )
            {
                if ( record._bLayered == SW_TRUE )
                    AssetCompositionInternal::addPending( state, assetID );
                else
                    listCandidate.push_back( assetID );
            }
        }
        vector<string> listLayered;
        for ( const string& assetID : listCandidate )
        {
            for ( const string& root : listRoot )
            {
                if ( AssetIO::hasAsset( AssetID{ AssetLayers::makeLayerAssetID( root, assetID ) } ) )
                {
                    listLayered.push_back( assetID );
                    break;
                }
            }
        }
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        for ( const string& assetID : listLayered )
        {
            AssetCompositionInternal::addPending( state, assetID );
        }
    }

    void AssetComposition::notifyRemapChanged( const vector<string>& listAssetID )
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        ++state._generation;
        for ( const string& assetID : listAssetID )
        {
            (void)state._mapRemapTag.erase( assetID ); // 옛 표의 줄이 물은 태그다 - 다시 읽으며 새 표의 의존을 적는다
            AssetCompositionInternal::addPending( state, assetID );
        }
    }

    void AssetComposition::takePendingReload( vector<string>& outListAssetID )
    {
        State& state = *_pState;
        {
            scoped_lock<mutex> lock{ state._mutex };
            outListAssetID.swap( state._listPendingReload );
            state._listPendingReload.clear();
        }
        VectorUtil::sort( outListAssetID );
    }

    void AssetComposition::collectTagDependentChanges( uint64& inoutRevision, vector<AssetDigestEntry>& outListEntry ) const
    {
        AssetCompositionInternal::collectChanges( *_pState, inoutRevision, true, outListEntry );
    }

    void AssetComposition::collectAllChanges( uint64& inoutRevision, vector<AssetDigestEntry>& outListEntry ) const
    {
        AssetCompositionInternal::collectChanges( *_pState, inoutRevision, false, outListEntry );
    }

    bool AssetComposition::isDigestMismatch( const AssetDigestEntry& entry ) const
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        const auto         it = state._mapRecord.find( entry._assetID );
        return it != state._mapRecord.end() && it->second._hash != entry._hash;
    }

    bool AssetComposition::isLayered( string_view assetID ) const
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        const auto         it = ContainerUtil::find( state._mapRecord, assetID );
        return it != state._mapRecord.end() && it->second._bLayered == SW_TRUE;
    }

    void AssetComposition::clear()
    {
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        state._mapRecord.clear();
        state._mapRemapTag.clear();
        state._mapVariantTag.clear();
        state._listPendingReload.clear();
        ++state._revision; // 이미 받은 번호가 새 기록을 가리지 않게 되돌리지 않는다
    }

    uint64 AssetComposition::countUnderDomain( string_view domain ) const
    {
        const auto countUnder = [domain]( const auto& mapByID )
        {
            uint64 count = 0;
            for ( const auto& entry : mapByID )
            {
                count += AssetPaths::isUnderDomain( entry.first, domain ) ? 1u : 0u;
            }
            return count;
        };
        State&             state = *_pState; // 잠금은 const 안에서도 잡는다(collectChanges 와 같다)
        scoped_lock<mutex> lock{ state._mutex };
        return countUnder( state._mapRecord ) + countUnder( state._mapRemapTag ) + countUnder( state._mapVariantTag );
    }

    void AssetComposition::removeDomain( string_view domain )
    {
        const auto isUnder = [domain]( const string& assetID )
        { return AssetPaths::isUnderDomain( assetID, domain ); };
        const auto eraseUnder = [&isUnder]( auto& mapByID )
        {
            for ( auto it = mapByID.begin(); it != mapByID.end(); )
            {
                it = isUnder( it->first ) ? mapByID.erase( it ) : std::next( it );
            }
        };
        State&             state = *_pState;
        scoped_lock<mutex> lock{ state._mutex };
        eraseUnder( state._mapRecord );
        eraseUnder( state._mapRemapTag );
        eraseUnder( state._mapVariantTag );
        (void)VectorUtil::removeIf( state._listPendingReload, isUnder );
    }

    /** @brief 상대가 보낸 줄입니다. 에셋 id 는 서버 색인이 GUID 로 푼 것이라(`NetSessionSubsystem::receive`) 상대가 길이를 정하지 못한다. */
    struct AssetDigestComparer::PeerTable
    {
        struct Line
        {
            uint64                         _hash{ 0 };
            optional<MonotonicNanoseconds> _suspectStartTime{}; ///< 어긋남을 처음 본 때. 비어 있으면 맞다
        };

        unordered_map<int32, unordered_map<string, Line>> _mapPeer{};
        bool                                              _bMaySuspect{ false }; ///< 어긋남을 본 줄이 있을 수 있다. 줄을 지우면 참으로 남을 수 있고(검사가 한 번 돌며 다시 정한다), 거짓이면 어긋난 줄이 없다
    };

    AssetDigestComparer::AssetDigestComparer( const AssetComposition& composition )
        : _composition{ composition }
        , _pTable{ sw::make_unique<PeerTable>() }
        , _revision{ 0 }
    {
    }

    AssetDigestComparer::~AssetDigestComparer() = default;

    bool AssetDigestComparer::addPeerLine( int32 peer, const AssetDigestEntry& entry, MonotonicNanoseconds now )
    {
        unordered_map<string, PeerTable::Line>& mapLine = _pTable->_mapPeer[peer];
        auto                                    it      = mapLine.find( entry._assetID );
        if ( it == mapLine.end() )
        {
            if ( mapLine.size() >= kMaxLinesPerPeer )
                return false;
            it = mapLine.try_emplace( entry._assetID ).first;
        }
        it->second._hash             = entry._hash;
        it->second._suspectStartTime = _composition.isDigestMismatch( entry ) ? optional<MonotonicNanoseconds>{ now } : nullopt;
        if ( it->second._suspectStartTime.has_value() )
            _pTable->_bMaySuspect = true;
        return true;
    }

    void AssetDigestComparer::removePeer( int32 peer )
    {
        (void)_pTable->_mapPeer.erase( peer );
    }

    void AssetDigestComparer::update( MonotonicNanoseconds now, Duration grace, vector<AssetDigestMismatch>& outListMismatch )
    {
        vector<AssetDigestEntry> listChanged;
        _composition.collectAllChanges( _revision, listChanged ); // id 순이다 - 줄마다 이분 탐색한다
        // 프레임마다 도는 자리다 — 합성이 그대로이고 어긋난 줄도 없으면 모든 상대의 줄(상대마다 4096 까지)을 훑지 않는다.
        if ( listChanged.empty() && _pTable->_bMaySuspect == false )
            return;
        bool       bAnySuspect = false;
        const auto isChanged   = [&listChanged]( const string& assetID )
        {
            return VectorUtil::findSortedBy<&AssetDigestEntry::_assetID>( listChanged, assetID ) != nullptr;
        };
        const size_t firstNew = outListMismatch.size();
        for ( auto& [peer, mapLine] : _pTable->_mapPeer )
        {
            for ( auto& [assetID, line] : mapLine )
            {
                if ( ( line._suspectStartTime.has_value() || isChanged( assetID ) ) == false )
                    continue;
                if ( _composition.isDigestMismatch( AssetDigestEntry{ assetID, line._hash } ) == false )
                {
                    line._suspectStartTime = nullopt;
                    continue;
                }
                if ( line._suspectStartTime.has_value() == false )
                    line._suspectStartTime = now;
                if ( now - *line._suspectStartTime >= grace )
                {
                    AssetDigestMismatch& mismatch = outListMismatch.emplace_back();
                    mismatch._peer                = peer;
                    mismatch._assetID             = assetID;
                    line._suspectStartTime        = nullopt;
                }
                bAnySuspect = bAnySuspect || line._suspectStartTime.has_value();
            }
        }
        _pTable->_bMaySuspect = bAnySuspect;
        // 해시 표 순서는 실행마다 다르다 - 끊는 순서 · 로그가 갈리지 않게 상대 · id 순으로 낸다.
        VectorUtil::sortRange( outListMismatch.begin() + static_cast<ptrdiff_t>( firstNew ), outListMismatch.end(), []( const AssetDigestMismatch& lhs, const AssetDigestMismatch& rhs )
        { return lhs._peer != rhs._peer ? lhs._peer < rhs._peer : lhs._assetID < rhs._assetID; } );
    }

    void AssetDigestComparer::clear()
    {
        _pTable->_mapPeer.clear();
    }
} // namespace sw
