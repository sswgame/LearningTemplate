#include "pch.h"

#include "Engine/UI/Document/UITextAssetCache.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    UITextAssetCache::UITextAssetCache( const utf8* pAssetTypeName, const utf8* pAssetLabel, UITextAssetParseFunction pParse )
        : AssetCacheBase{ AssetCacheBase::Tracking::counted( pAssetTypeName ) } // 캐시는 엔진 범위마다 있어(엔진을 다시 세우면 새 캐시) 같은 이름의 칸을 이어 쓴다
        , _table{ kMemoryTag }
        , _memoryTextMutex{}
        , _mapPathToMemoryText{}
        , _onReloaded{}
        , _pAssetTypeName{ pAssetTypeName }
        , _pAssetLabel{ pAssetLabel }
        , _pParse{ pParse }
        , _pPinType{ nullptr }
        , _onPinned{}
    {
    }

    UITextAssetCache::~UITextAssetCache() = default;

    void UITextAssetCache::setPinType( const AssetTypeDesc& type, UITextAssetPinnedDelegate onPinned )
    {
        _pPinType = &type;
        _onPinned = onPinned;
    }

    AssetPin UITextAssetCache::pinAsset( string_view relativePath )
    {
        if ( _pPinType == nullptr || AssetTypeRegistry::isPathOfType( relativePath, *_pPinType ) == false )
            return {};
        const expected<shared_ptr<const void>> asset = loadAsset( relativePath, AssetTagSet{} );
        if ( asset.has_value() == false )
            return {}; // 여는 쪽이 같은 오류를 받아 남긴다
        if ( _onPinned.isBound() )
            _onPinned( relativePath );
        return AssetPin{ *asset, {} }; // 읽기가 끝났으므로 기다릴 로드가 없다
    }

    string UITextAssetCache::makeKey( const string& path, const AssetTagSet& tagOverride )
    {
        string key = path;
        for ( const string& tag : tagOverride.getTags() )
        {
            key += '|'; // 경로에 들지 않는 글자 — 엔진 판(경로 그대로)과 겹치지 않는다
            key += tag;
        }
        return key;
    }

    expected<shared_ptr<const void>> UITextAssetCache::parseText( string_view text, string_view path, const AssetTagSet& tagOverride )
    {
        _parseCount.add();
        // 에셋 id 로 읽는다 — 조건(`_when`) · 덮어쓰기 층 · 다시 읽기 기록이 이 경로를 쓴다. 변형은 바꿔 끼운 태그로 합치고 기록하지 않는다.
        return _pParse( text, path, AssetComposer::forDocument().withAsset( AssetID{ path } ).withTagOverride( tagOverride ) );
    }

    expected<shared_ptr<const void>> UITextAssetCache::loadAsset( string_view path, const AssetTagSet& tagOverride )
    {
        const string                  normalized = AssetIndex::toCacheKey( path );
        const string                  key        = makeKey( normalized, tagOverride );
        const shared_ptr<const Entry> pHeld      = _table.findLive( key );
        if ( pHeld != nullptr )
        {
            getCacheStats().recordHit();
            return pHeld->_asset;
        }

        getCacheStats().recordMiss();
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const uint32          generation = _table.getGeneration(); // 글을 읽기 앞에 받는다 — 워커가 읽는 사이 다시 읽거나 비우면 옛 글이 표에 들지 않는다
        string                text;
        if ( readText( normalized, AssetID{ path }, text ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the UI text asset was not found", path }.appendDetail( " (" ).appendDetail( _pAssetLabel ).appendDetail( ")" ) );
        expected<shared_ptr<const void>> asset = parseText( text, path, tagOverride );
        if ( asset.has_value() == false )
            return asset;
        return hold( key, Entry{ normalized, tagOverride, *asset }, generation );
    }

    shared_ptr<const void> UITextAssetCache::hold( const string& key, Entry entry, uint32 generation )
    {
        return _table.finishLoad( key, sw::make_shared<Entry>( std::move( entry ) ), 0, generation )->_asset;
    }

    void UITextAssetCache::registerMemoryText( string_view path, string_view text )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const string          key = AssetIndex::toCacheKey( path );
        {
            scoped_lock<mutex> lock{ _memoryTextMutex };
            _mapPathToMemoryText[key] = string( text );
        }
        (void)_table.eraseIf( [&key]( const string& /*entryKey*/, const Entry& entry )
        { return entry._path == key; } );
    }

    bool UITextAssetCache::isCached( string_view relativePath ) const
    {
        const string key     = AssetIndex::toCacheKey( relativePath );
        bool         bCached = false;
        _table.forEachLive( [&key, &bCached]( const string& /*entryKey*/, const Entry& entry, uint32 /*referenceCount*/ )
        { bCached = bCached || entry._path == key; } );
        return bCached;
    }

    void UITextAssetCache::clear()
    {
        {
            scoped_lock<mutex> lock{ _memoryTextMutex };
            _mapPathToMemoryText.clear();
        }
        _table.clear(); // 글을 먼저 비운다 — 거꾸로면 그 사이 워커가 옛 메모리 글을 새 세대로 표에 넣는다
        getCacheStats().recordClear();
    }

    size_t UITextAssetCache::evictDomain( string_view domain )
    {
        {
            scoped_lock<mutex> lock{ _memoryTextMutex };
            for ( auto it = _mapPathToMemoryText.begin(); it != _mapPathToMemoryText.end(); )
            {
                it = AssetPaths::isUnderDomain( it->first, domain ) ? _mapPathToMemoryText.erase( it ) : std::next( it );
            }
        }
        return _table.eraseIf( [domain]( const string& /*entryKey*/, const Entry& entry )
        { return AssetPaths::isUnderDomain( entry._path, domain ); } );
    }

    bool UITextAssetCache::readText( const string& key, const AssetID& assetID, string& outText ) const
    {
        {
            scoped_lock<mutex> lock{ _memoryTextMutex };
            const auto         memory = _mapPathToMemoryText.find( key );
            if ( memory != _mapPathToMemoryText.end() )
            {
                outText = memory->second;
                return true;
            }
        }
        // 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다(OS 절대 경로 · 작업 경로도 거기서 읽는다) — 실패 뒤 디스크를 다시 읽지 않는다.
        return AssetIO::readTextAsset( assetID, outText );
    }

    ReloadResult UITextAssetCache::reload( const AssetID& assetID )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // 처음 읽을 때와 같은 태그 — 다시 읽은 에셋도 같은 줄에서 센다
        const string_view     relativePath = assetID.view();
        const string          key          = AssetIndex::toCacheKey( relativePath );
        string                text;
        if ( readText( key, assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "UITextAssetCache.ReloadFailedNotFound", "[UI] %# reload failed - not found, keeping the old one: %#", _pAssetLabel, relativePath );
            return ReloadResult::Failed;
        }
        // 그 경로의 엔진 판과 변형을 모두 다시 읽는다(글은 하나다). 들고 있지 않으면 엔진 판을 읽어 둔다 — 예전 규칙 그대로다.
        vector<AssetTagSet> listTagOverride;
        _table.forEachLive( [&key, &listTagOverride]( const string& /*entryKey*/, const Entry& entry, uint32 /*referenceCount*/ )
        {
            if ( entry._path == key )
                listTagOverride.push_back( entry._tagOverride );
        } );
        if ( listTagOverride.empty() )
            listTagOverride.emplace_back();
        bool bReplaced = false;
        for ( const AssetTagSet& tagOverride : listTagOverride )
        {
            const expected<shared_ptr<const void>> asset = parseText( text, relativePath, tagOverride );
            if ( asset.has_value() == false )
            {
                SW_LOG_ERROR_ID( "UITextAssetCache.ReloadFailedKeepingOld", "[UI] %# reload failed, keeping the old one: %#", _pAssetLabel, asset.error() );
                continue;
            }
            // 강한 표는 칸을 떼고 새로 넣어 바꾼다(`AssetLoadTable::reloadShared` 는 약한 표의 판 사슬이다). 옛 에셋을 쥔 화면은 알림을 받고 다시 짓는다.
            const string entryKey = makeKey( key, tagOverride );
            _table.erase( entryKey );
            (void)hold( entryKey, Entry{ key, tagOverride, *asset }, _table.getGeneration() );
            bReplaced = true;
        }
        if ( bReplaced == false )
            return ReloadResult::Failed; // 판마다 오류를 남겼고 옛 판을 그대로 쓴다
        _onReloaded.broadcast( key );
        return ReloadResult::Reloaded;
    }

    bool UITextAssetCache::reloadComposed( string_view relativePath )
    {
        if ( isCached( relativePath ) == false )
            return false;
        (void)reload( AssetID{ relativePath } ); // 들고 있으면 맡았다 — 실패는 다시 읽기가 오류로 남기고 옛 판을 쓴다
        return true;
    }
} // namespace sw
