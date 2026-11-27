#include "pch.h"

#include "Editor/Panels/ContentBrowser/Model/ContentBrowserCollectionStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Config/EditorPaths.h"

#include "Engine/Content/AssetRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct ContentBrowserCollectionStoreInternal
        {
            static constexpr utf8 kSeparator      = '\t';
            static constexpr utf8 kSearchKind     = 's'; ///< 바꾼 항목 표지의 머리 — 저장 검색
            static constexpr utf8 kCollectionKind = 'c'; ///< 바꾼 항목 표지의 머리 — 컬렉션

            /** @brief 탭으로 나눈 칸을 @p outListField 에 담습니다(빈 칸 포함). */
            static void splitProperties( string_view line, vector<string_view>& outListField )
            {
                outListField.clear();
                size_t start = 0;
                while ( true )
                {
                    const size_t end = line.find( kSeparator, start );
                    if ( end == string_view::npos )
                    {
                        outListField.push_back( line.substr( start ) );
                        return;
                    }
                    outListField.push_back( line.substr( start, end - start ) );
                    start = end + 1;
                }
            }

            /** @brief 칸 안의 탭 · 줄바꿈은 공백으로 바꿉니다(줄 형식이 깨지지 않게). */
            static string sanitize( string_view text )
            {
                string clean( text );
                for ( utf8& ch : clean )
                {
                    if ( ch == '\t' || ch == '\n' || ch == '\r' )
                        ch = ' ';
                }
                return clean;
            }

            /** @brief 에셋 id 나 GUID 참조 글을 컬렉션이 드는 참조 글로 바꿉니다 — 색인에 있는 경로는 GUID 가 된다. */
            static string toReference( string_view assetID )
            {
                return AssetRegistry::isReferenceText( assetID ) ? string( assetID ) : AssetRegistry::makeIndexedReferenceText( assetID );
            }

            template <typename TBuilder>
            static void appendSearch( TBuilder& text, const ContentBrowserSavedSearch& search )
            {
                text.appendFormat( "search\t%#\t%#\t%#\n", sanitize( search._name ), sanitize( search._typeFilterLabel ), sanitize( search._searchText ) );
            }

            template <typename TBuilder>
            static void appendCollection( TBuilder& text, const ContentBrowserCollection& collection )
            {
                // 빈 컬렉션도 남도록 머리 줄을 하나 둔다(에셋 칸이 빈 줄)
                const string name = sanitize( collection.getName() );
                text.appendFormat( "collection\t%#\t\n", name );
                for ( const string& reference : collection.getAssetReferences() )
                    text.appendFormat( "collection\t%#\t%#\n", name, sanitize( reference ) );
            }
        };
    } // namespace

    string ContentBrowserCollection::getAssetID( size_t index ) const
    {
        const string&                        reference = _listAssetReference[index];
        const expected<AssetReferenceTarget> target    = AssetRegistry::readReferenceText( reference );
        return target.has_value() ? target->_path : reference;
    }

    bool ContentBrowserCollection::add( string_view assetID )
    {
        string reference = ContentBrowserCollectionStoreInternal::toReference( assetID );
        if ( _uniqueAssetReference.insert( reference ).second == false )
            return false;
        _listAssetReference.push_back( std::move( reference ) );
        return true;
    }

    bool ContentBrowserCollection::remove( string_view assetID )
    {
        const string reference = ContentBrowserCollectionStoreInternal::toReference( assetID );
        if ( _uniqueAssetReference.erase( reference ) == 0 )
            return false;
        (void)VectorUtil::removeValue( _listAssetReference, reference ); // 색인에 있었으니 목록에도 있다
        return true;
    }

    ContentBrowserCollectionStore::ContentBrowserCollectionStore()
        : _listSavedSearch{}
        , _listCollection{}
        , _localBaseline{}
        , _sharedBaseline{}
        , _listLocalChanged{}
        , _listSharedChanged{}
        , _bLocalUnread{ SW_FALSE }
        , _bSharedUnread{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ContentBrowserCollectionStore::markChanged( utf8 kind, string_view name, bool bShared )
    {
        vector<string>& listChanged = bShared ? _listSharedChanged : _listLocalChanged;
        string          key( 1, kind );
        key.append( name.data(), name.size() );
        if ( VectorUtil::contains( listChanged, key ) == false )
            listChanged.push_back( std::move( key ) );
    }

    bool ContentBrowserCollectionStore::saveSearch( const ContentBrowserSavedSearch& search )
    {
        if ( search._name.empty() )
            return false;
        markChanged( ContentBrowserCollectionStoreInternal::kSearchKind, search._name, search._bShared );
        for ( ContentBrowserSavedSearch& existing : _listSavedSearch )
        {
            if ( existing._name == search._name && existing._bShared == search._bShared )
            {
                existing = search;
                return true;
            }
        }
        _listSavedSearch.push_back( search );
        return true;
    }

    bool ContentBrowserCollectionStore::removeSearch( string_view name, bool bShared )
    {
        const size_t sizeBefore = _listSavedSearch.size();
        _listSavedSearch.erase( std::remove_if( _listSavedSearch.begin(), _listSavedSearch.end(), [name, bShared]( const ContentBrowserSavedSearch& search )
        { return search._name == name && search._bShared == bShared; } ),
                                _listSavedSearch.end() );
        if ( _listSavedSearch.size() == sizeBefore )
            return false;
        markChanged( ContentBrowserCollectionStoreInternal::kSearchKind, name, bShared );
        return true;
    }

    bool ContentBrowserCollectionStore::createCollection( string_view name, bool bShared )
    {
        if ( name.empty() || findCollection( name, bShared ) != nullptr )
            return false;
        string cleanName = ContentBrowserCollectionStoreInternal::sanitize( name );
        markChanged( ContentBrowserCollectionStoreInternal::kCollectionKind, cleanName, bShared );
        _listCollection.push_back( ContentBrowserCollection{ cleanName, bShared } );
        return true;
    }

    bool ContentBrowserCollectionStore::removeCollection( string_view name, bool bShared )
    {
        const size_t sizeBefore = _listCollection.size();
        _listCollection.erase( std::remove_if( _listCollection.begin(), _listCollection.end(), [name, bShared]( const ContentBrowserCollection& collection )
        { return collection.getName() == name && collection.isShared() == bShared; } ),
                               _listCollection.end() );
        if ( _listCollection.size() == sizeBefore )
            return false;
        markChanged( ContentBrowserCollectionStoreInternal::kCollectionKind, name, bShared );
        return true;
    }

    bool ContentBrowserCollectionStore::addToCollection( string_view name, bool bShared, string_view assetID )
    {
        ContentBrowserCollection* const pCollection = findCollectionMutable( name, bShared );
        if ( pCollection == nullptr || pCollection->add( assetID ) == false )
            return false;
        markChanged( ContentBrowserCollectionStoreInternal::kCollectionKind, name, bShared );
        return true;
    }

    bool ContentBrowserCollectionStore::removeFromCollection( string_view name, bool bShared, string_view assetID )
    {
        ContentBrowserCollection* const pCollection = findCollectionMutable( name, bShared );
        if ( pCollection == nullptr || pCollection->remove( assetID ) == false )
            return false;
        markChanged( ContentBrowserCollectionStoreInternal::kCollectionKind, name, bShared );
        return true;
    }

    const ContentBrowserCollection* ContentBrowserCollectionStore::findCollection( string_view name, bool bShared ) const
    {
        for ( const ContentBrowserCollection& collection : _listCollection )
        {
            if ( collection.getName() == name && collection.isShared() == bShared )
                return &collection;
        }
        return nullptr;
    }

    ContentBrowserCollection* ContentBrowserCollectionStore::findCollectionMutable( string_view name, bool bShared )
    {
        return const_cast<ContentBrowserCollection*>( findCollection( name, bShared ) );
    }

    string ContentBrowserCollectionStore::toText( bool bShared ) const
    {
        using Internal = ContentBrowserCollectionStoreInternal;
        StringBuilder<constant::buffer::kMax4096> text;
        for ( const ContentBrowserSavedSearch& search : _listSavedSearch )
        {
            if ( search._bShared == bShared )
                Internal::appendSearch( text, search );
        }
        for ( const ContentBrowserCollection& collection : _listCollection )
        {
            if ( collection.isShared() == bShared )
                Internal::appendCollection( text, collection );
        }
        return string( text.view() );
    }

    string ContentBrowserCollectionStore::makeItemText( string_view key, bool bShared ) const
    {
        using Internal = ContentBrowserCollectionStoreInternal;
        StringBuilder<constant::buffer::kMax1024> text;
        const string_view                         name = key.substr( 1 );
        if ( key.front() == Internal::kSearchKind )
        {
            for ( const ContentBrowserSavedSearch& search : _listSavedSearch )
            {
                if ( search._name == name && search._bShared == bShared )
                    Internal::appendSearch( text, search );
            }
        }
        else if ( const ContentBrowserCollection* pCollection = findCollection( name, bShared ) )
        {
            Internal::appendCollection( text, *pCollection );
        }
        return string( text.view() );
    }

    void ContentBrowserCollectionStore::copyItemFrom( const ContentBrowserCollectionStore& source, string_view key, bool bShared )
    {
        const string_view name = key.substr( 1 );
        if ( key.front() == ContentBrowserCollectionStoreInternal::kSearchKind )
        {
            (void)removeSearch( name, bShared );
            for ( const ContentBrowserSavedSearch& search : source._listSavedSearch )
            {
                if ( search._name == name && search._bShared == bShared )
                    _listSavedSearch.push_back( search );
            }
            return;
        }
        (void)removeCollection( name, bShared );
        if ( const ContentBrowserCollection* pCollection = source.findCollection( name, bShared ) )
            _listCollection.push_back( *pCollection );
    }

    bool ContentBrowserCollectionStore::fromText( string_view text, bool bShared )
    {
        _listSavedSearch.erase( std::remove_if( _listSavedSearch.begin(), _listSavedSearch.end(), [bShared]( const ContentBrowserSavedSearch& search )
        { return search._bShared == bShared; } ),
                                _listSavedSearch.end() );
        _listCollection.erase( std::remove_if( _listCollection.begin(), _listCollection.end(), [bShared]( const ContentBrowserCollection& collection )
        { return collection.isShared() == bShared; } ),
                               _listCollection.end() );
        vector<string_view> listField;
        bool                bAllKnown = true;
        size_t              lineStart = 0;
        while ( lineStart < text.size() )
        {
            size_t lineEnd = text.find( '\n', lineStart );
            if ( lineEnd == string_view::npos )
                lineEnd = text.size();
            string_view line = text.substr( lineStart, lineEnd - lineStart );
            lineStart        = lineEnd + 1;
            if ( line.empty() == false && line.back() == '\r' )
                line = line.substr( 0, line.size() - 1 );
            if ( line.empty() )
                continue;
            ContentBrowserCollectionStoreInternal::splitProperties( line, listField );
            if ( listField.size() == 4 && listField[0] == "search" && listField[1].empty() == false )
            {
                (void)saveSearch( ContentBrowserSavedSearch{ string( listField[1] ), string( listField[2] ), string( listField[3] ), bShared } );
                continue;
            }
            if ( listField.size() == 3 && listField[0] == "collection" && listField[1].empty() == false )
            {
                if ( findCollection( listField[1], bShared ) == nullptr )
                    (void)createCollection( listField[1], bShared );
                if ( listField[2].empty() == false )
                    (void)addToCollection( listField[1], bShared, listField[2] ); // 옛 경로 줄은 여기서 GUID 가 된다
                continue;
            }
            bAllKnown = false;
        }
        ( bShared ? _listSharedChanged : _listLocalChanged ).clear(); // 읽은 것이 기준이다 — 읽는 동안 더한 것은 바꾼 항목이 아니다
        return bAllKnown;
    }

    bool ContentBrowserCollectionStore::mergeOutsideChanges( string_view diskText, bool bShared )
    {
        ContentBrowserCollectionStore onDisk;
        if ( onDisk.fromText( diskText, bShared ) == false )
            return false; // 밖의 판에 모르는 줄(병합 충돌 표시)이 있다 — 다시 쓰면 그 줄을 잃는다
        ContentBrowserCollectionStore before;
        (void)before.fromText( bShared ? _sharedBaseline : _localBaseline, bShared ); // 다 읽은 글만 기준이 된다(`loadFile`)
        const vector<string> listChanged = bShared ? _listSharedChanged : _listLocalChanged;
        for ( const string& key : listChanged )
        {
            if ( onDisk.makeItemText( key, bShared ) != before.makeItemText( key, bShared ) )
                return false; // 같은 항목을 밖에서도 고쳤다 — 어느 쪽을 남길지 고르지 않는다
        }
        for ( const string& key : listChanged )
            onDisk.copyItemFrom( *this, key, bShared );
        (void)fromText( onDisk.toText( bShared ), bShared );                // 밖에서 바꾼 다른 항목을 받아들인다
        ( bShared ? _listSharedChanged : _listLocalChanged ) = listChanged; // 쓰기가 지면 다음 저장이 다시 얹는다
        return true;
    }

    void ContentBrowserCollectionStore::loadFiles( const AbsolutePath& localFilePath, const AbsolutePath& sharedFilePath )
    {
        _bLocalUnread  = loadFile( localFilePath, false ) ? SW_FALSE : SW_TRUE;
        _bSharedUnread = loadFile( sharedFilePath, true ) ? SW_FALSE : SW_TRUE;
    }

    bool ContentBrowserCollectionStore::loadFile( const AbsolutePath& filePath, bool bShared )
    {
        string& baseline = bShared ? _sharedBaseline : _localBaseline;
        baseline.clear();
        if ( filePath.empty() )
            return true;
        string                 text;
        const OptionalFileRead read  = FileUtil::readOptionalTextFile( filePath, text );
        const bool             bRead = read == OptionalFileRead::Missing || ( read == OptionalFileRead::Read && fromText( StringUtil::skipUTF8Bom( text ), bShared ) );
        if ( bRead == false )
            SW_LOG_ERROR_ID( "ContentBrowserCollectionStore.NotRead", "Content Browser collections '%#' could not be read completely - it is not written back until it is fixed and the editor is reopened", string( filePath.str() ).c_str() );
        else if ( read == OptionalFileRead::Read )
            baseline = string( StringUtil::skipUTF8Bom( text ) );
        return bRead;
    }

    bool ContentBrowserCollectionStore::saveFile( const AbsolutePath& filePath, bool bShared )
    {
        if ( ( bShared ? _bSharedUnread : _bLocalUnread ) == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "ContentBrowserCollectionStore.NotOverwritten", "Content Browser collections were not saved: '%#' was not read completely and writing would lose the rest of it", string( filePath.str() ).c_str() );
            return false;
        }
        string                 diskText;
        const OptionalFileRead read     = filePath.empty() ? OptionalFileRead::Missing : FileUtil::readOptionalTextFile( filePath, diskText );
        string&                baseline = bShared ? _sharedBaseline : _localBaseline;
        const string_view      onDisk   = read == OptionalFileRead::Read ? StringUtil::skipUTF8Bom( diskText ) : string_view{};
        if ( read == OptionalFileRead::Failed || ( onDisk != string_view( baseline ) && mergeOutsideChanges( onDisk, bShared ) == false ) )
        {
            SW_LOG_ERROR_ID( "ContentBrowserCollectionStore.ChangedOnDisk", "Content Browser collections were not saved: '%#' changed on disk after it was read and the same entry was changed there too (or it could not be read) - reopen the editor to load it",
                             string( filePath.str() ).c_str() );
            return false;
        }
        const string text = toText( bShared );
        if ( filePath.empty() || FileUtil::writeTextFile( filePath, text ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "ContentBrowserCollectionStore.NotSaved", "Content Browser collections could not be saved to %#", string( filePath.str() ).c_str() );
            return false;
        }
        baseline = text;
        ( bShared ? _listSharedChanged : _listLocalChanged ).clear();
        return true;
    }

    AbsolutePath ContentBrowserCollectionStore::getLocalFilePath()
    {
        return EditorPaths::resolveEditorStateFile( kLocalFileName );
    }

    AbsolutePath ContentBrowserCollectionStore::getSharedFilePath()
    {
        return ProcessRoots::get()._project.join( kSharedFileName );
    }
} // namespace sw::editor
