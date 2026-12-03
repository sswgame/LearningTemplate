#include "pch.h"

#include "Engine/Serialization/Compose/AssetComposition.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Foundation/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Serialization/Compose/AssetTags.h"

namespace sw
{
    namespace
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
                return VectorUtil::containsIf( _listLoadTag, []( const string& tag )
                {
                    const AssetTagAxis* pAxis = AssetTags::findAxisOfTag( tag );
                    return pAxis == nullptr || pAxis->_scope == AssetTagScope::Shared;
                } );
            }
        };
    } // namespace

    struct AssetComposition::State
    {
        mutex                                         _mutex{};
        vector<string>                                _listLayerRoot{};
        unordered_map<string, AssetCompositionRecord> _mapRecord{};     ///< 에셋 id 로 합성한 에셋 모두
        unordered_map<string, vector<string>>         _mapRemapTag{};   ///< 경로 교체가 물은 로드 축 태그(`recordRemap`)
        unordered_map<string, vector<string>>         _mapVariantTag{}; ///< 바꿔 끼운 태그로 합친 변형이 물은 로드 축 태그(`recordVariant`)
        vector<string>                                _listPendingReload{};
        uint64                                        _revision{ 0 };         ///< 기록의 결과가 바뀔 때마다 는다
        optional<uint32>                              _inheritanceMaxDepth{}; ///< 데이터 상속 깊이 상한 사본(`setInheritanceMaxDepth`)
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

            /** @brief 번호 @p inoutRevision 뒤에 바뀐 기록을 모읍니다. @p bVaryingOnly 면 로드 축 · 층에 기댄 것만입니다. */
            static void collectChanges( AssetComposition::State& state, uint64& inoutRevision, bool bVaryingOnly, vector<AssetDigestEntry>& outListEntry )
            {
                outListEntry.clear();
                {
                    ScopedLock<mutex> lock{ state._mutex };
                    if ( state._revision == inoutRevision )
                        return; // 프레임마다 묻는 자리다 - 대개 여기서 끝난다
                    for ( const auto& [assetID, record] : state._mapRecord )
                    {
                        if ( record._revision > inoutRevision && ( bVaryingOnly == false || record.isComparedBetweenPeers() ) )
                            outListEntry.push_back( AssetDigestEntry{ assetID, record._hash } );
                    }
                    inoutRevision = state._revision;
                }
                VectorUtil::sort( outListEntry, []( const AssetDigestEntry& lhs, const AssetDigestEntry& rhs )
                { return lhs._assetID < rhs._assetID; } );
            }
        };
    } // namespace

} // namespace sw

namespace sw
{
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
            State&            state = *_pState;
            ScopedLock<mutex> lock{ state._mutex };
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
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        return state._listLayerRoot;
    }

    void AssetComposition::setInheritanceMaxDepth( uint32 maxDepth )
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        state._inheritanceMaxDepth = maxDepth;
    }

    optional<uint32> AssetComposition::findInheritanceMaxDepth() const
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        return state._inheritanceMaxDepth;
    }

    string AssetLayers::makeLayerAssetID( string_view root, string_view assetID )
    {
        string layerID{ root };
        layerID += '/';
        layerID += assetID;
        return layerID;
    }

    void AssetComposition::record( string_view assetID, const vector<string>& listLoadTag, bool bLayered, string_view composedText )
    {
        State&            state = *_pState;
        const string      key{ assetID };
        const uint64      hash = Hash::compute( composedText, TextCase::Exact ); // 기대지 않은 합성도 든다 - 상대가 층을 얹어 읽은 표와 맞댄다(파싱에 견주면 값싸다)
        ScopedLock<mutex> lock{ state._mutex };
        const auto [itRecord, bInserted] = state._mapRecord.try_emplace( key );
        AssetCompositionRecord& record   = itRecord->second;
        if ( bInserted || record._hash != hash )
            record._revision = ++state._revision;
        record._listLoadTag = listLoadTag;
        record._hash        = hash;
        record._bLayered    = bLayered ? SW_TRUE : SW_FALSE;
    }

    void AssetComposition::recordRemap( string_view assetID, const vector<string>& listLoadTag )
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        vector<string>&   listTag = state._mapRemapTag[string{ assetID }];
        for ( const string& tag : listLoadTag )
        {
            VectorUtil::addUnique( listTag, tag );
        }
    }

    void AssetComposition::recordVariant( string_view assetID, const vector<string>& listLoadTag )
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        vector<string>&   listTag = state._mapVariantTag[string{ assetID }];
        for ( const string& tag : listLoadTag )
        {
            VectorUtil::addUnique( listTag, tag );
        }
    }

    void AssetComposition::notifyTagsChanged( const vector<string>& listChangedTag )
    {
        State&     state      = *_pState;
        const auto isAffected = [&listChangedTag]( const vector<string>& listTag )
        {
            return VectorUtil::containsIf( listTag, [&listChangedTag]( const string& tag )
            { return VectorUtil::contains( listChangedTag, tag ); } );
        };
        ScopedLock<mutex> lock{ state._mutex };
        for ( const auto& [assetID, record] : state._mapRecord )
        {
            if ( isAffected( record._listLoadTag ) )
                AssetCompositionInternal::addPending( state, assetID );
        }
        for ( const auto& [assetID, listTag] : state._mapRemapTag )
        {
            if ( isAffected( listTag ) )
                AssetCompositionInternal::addPending( state, assetID );
        }
        for ( const auto& [assetID, listTag] : state._mapVariantTag )
        {
            if ( isAffected( listTag ) )
                AssetCompositionInternal::addPending( state, assetID );
        }
    }

    void AssetComposition::notifyLayersChanged( const vector<string>& listRoot )
    {
        // 층 파일이 있는지는 잠금 밖에서 본다(파일 · 팩 색인을 읽는다). 후보는 에셋 id 로 합성한 적이 있는 것 — 읽지 않은 에셋은 다음 읽기가 새 층을 본다.
        vector<string> listCandidate;
        {
            State&            state = *_pState;
            ScopedLock<mutex> lock{ state._mutex };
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
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        for ( const string& assetID : listLayered )
        {
            AssetCompositionInternal::addPending( state, assetID );
        }
    }

    void AssetComposition::takePendingReload( vector<string>& outListAssetID )
    {
        State& state = *_pState;
        {
            ScopedLock<mutex> lock{ state._mutex };
            outListAssetID.swap( state._listPendingReload );
            state._listPendingReload.clear();
        }
        VectorUtil::sort( outListAssetID );
    }

    void AssetComposition::collectDigest( vector<AssetDigestEntry>& outListEntry ) const
    {
        outListEntry.clear();
        {
            State&            state = *_pState;
            ScopedLock<mutex> lock{ state._mutex };
            for ( const auto& [assetID, record] : state._mapRecord )
            {
                if ( record.isComparedBetweenPeers() )
                    outListEntry.push_back( AssetDigestEntry{ assetID, record._hash } );
            }
        }
        VectorUtil::sort( outListEntry, []( const AssetDigestEntry& lhs, const AssetDigestEntry& rhs )
        { return lhs._assetID < rhs._assetID; } );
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
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        const auto        it = state._mapRecord.find( entry._assetID );
        return it != state._mapRecord.end() && it->second._hash != entry._hash;
    }

    bool AssetComposition::isLayered( string_view assetID ) const
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        const auto        it = ContainerUtil::find( state._mapRecord, assetID );
        return it != state._mapRecord.end() && it->second._bLayered == SW_TRUE;
    }

    void AssetComposition::clear()
    {
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        state._mapRecord.clear();
        state._mapRemapTag.clear();
        state._mapVariantTag.clear();
        state._listPendingReload.clear();
        ++state._revision; // 이미 받은 번호가 새 기록을 가리지 않게 되돌리지 않는다
    }

    uint64 AssetComposition::countUnderDomain( string_view domain ) const
    {
        StringBuilder<constant::buffer::kMax256> prefix;
        prefix.appendFormat( "%#/", domain );
        const auto countUnder = [&prefix]( const auto& mapByID )
        {
            uint64 count = 0;
            for ( const auto& entry : mapByID )
            {
                count += StringUtil::startsWith( entry.first, prefix.view() ) ? 1u : 0u;
            }
            return count;
        };
        State&            state = *_pState; // 잠금은 const 안에서도 잡는다(collectDigest 와 같다)
        ScopedLock<mutex> lock{ state._mutex };
        return countUnder( state._mapRecord ) + countUnder( state._mapRemapTag ) + countUnder( state._mapVariantTag );
    }

    void AssetComposition::removeDomain( string_view domain )
    {
        StringBuilder<constant::buffer::kMax256> prefix;
        prefix.appendFormat( "%#/", domain );
        const auto isUnder = [&prefix]( const string& assetID )
        { return StringUtil::startsWith( assetID, prefix.view() ); };
        const auto eraseUnder = [&isUnder]( auto& mapByID )
        {
            for ( auto it = mapByID.begin(); it != mapByID.end(); )
            {
                it = isUnder( it->first ) ? mapByID.erase( it ) : std::next( it );
            }
        };
        State&            state = *_pState;
        ScopedLock<mutex> lock{ state._mutex };
        eraseUnder( state._mapRecord );
        eraseUnder( state._mapRemapTag );
        eraseUnder( state._mapVariantTag );
        (void)VectorUtil::removeIf( state._listPendingReload, isUnder );
    }

    AssetDigestComparer::AssetDigestComparer( const AssetComposition& composition )
        : _composition{ composition }
        , _listLine{}
        , _revision{ 0 }
    {
    }

    bool AssetDigestComparer::addPeerLine( int32 peer, const AssetDigestEntry& entry, MonotonicNanoseconds now )
    {
        const optional<MonotonicNanoseconds> suspectStartTime = _composition.isDigestMismatch( entry ) ? optional<MonotonicNanoseconds>{ now } : nullopt;
        uint32                               lineCount        = 0;
        for ( PeerLine& line : _listLine )
        {
            if ( line._peer != peer )
                continue;
            ++lineCount;
            if ( line._entry._assetID == entry._assetID )
            {
                line._entry._hash      = entry._hash;
                line._suspectStartTime = suspectStartTime;
                return true;
            }
        }
        if ( lineCount >= kMaxLinesPerPeer )
            return false;
        PeerLine& line         = _listLine.emplace_back();
        line._peer             = peer;
        line._entry            = entry;
        line._suspectStartTime = suspectStartTime;
        return true;
    }

    void AssetDigestComparer::removePeer( int32 peer )
    {
        (void)VectorUtil::removeIf( _listLine, [peer]( const PeerLine& line )
        { return line._peer == peer; } );
    }

    void AssetDigestComparer::update( MonotonicNanoseconds now, Duration grace, vector<AssetDigestMismatch>& outListMismatch )
    {
        vector<AssetDigestEntry> listChanged;
        _composition.collectAllChanges( _revision, listChanged );
        for ( PeerLine& line : _listLine )
        {
            const bool bChanged = listChanged.empty() == false && VectorUtil::containsIf( listChanged, [&line]( const AssetDigestEntry& changed )
            { return changed._assetID == line._entry._assetID; } );
            if ( ( bChanged || line._suspectStartTime.has_value() ) == false )
                continue;
            if ( _composition.isDigestMismatch( line._entry ) == false )
            {
                line._suspectStartTime = nullopt;
                continue;
            }
            if ( line._suspectStartTime.has_value() == false )
                line._suspectStartTime = now;
            if ( now - *line._suspectStartTime >= grace )
            {
                AssetDigestMismatch& mismatch = outListMismatch.emplace_back();
                mismatch._peer                = line._peer;
                mismatch._assetID             = line._entry._assetID;
                line._suspectStartTime        = nullopt;
            }
        }
    }

    void AssetDigestComparer::clear()
    {
        _listLine.clear();
    }
} // namespace sw
