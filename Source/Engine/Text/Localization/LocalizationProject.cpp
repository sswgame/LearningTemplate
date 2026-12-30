#include "pch.h"

#include "Engine/Text/Localization/LocalizationProject.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/CultureInfo.h"
#include "Engine/Text/Localization/LocalizationBinaryTable.h"

#include <type_traits>

namespace sw
{
    /** @brief 원본 · 번역 표의 루트(`<SourceStringTable culture>` · `<TranslationTable culture>`)입니다. */
    REFLECT()
    struct LocalizationTableDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _culture;
    };

    /** @brief 목록 원소 `<item>글</item>` 하나입니다(출처 · 문화권 · 표 이름 · 코드 뿌리 · 규칙 원소). */
    REFLECT()
    struct LocalizationItemDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Text )
        string _text;
    };

    /** @brief 원본 표의 `<entry key source context comment maxLength>` 입니다. */
    REFLECT()
    struct SourceTextEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key;
        PROPERTY( Required )
        string _source;
        PROPERTY()
        string _context;
        PROPERTY()
        string _comment;
        PROPERTY()
        uint32 _maxLength{ 0 }; ///< 0 = 제한 없음
    };

    /** @brief 번역 표의 `<entry key text sourceHash review translatorComment>` 입니다. */
    REFLECT()
    struct TranslationEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key;
        PROPERTY( Required )
        string _text;
        PROPERTY()
        string _sourceHash; ///< 16 자리 16 진수(읽은 뒤 `Hash::tryParseText`)
        PROPERTY( Name = "review" )
        bool _bReview{ false }; ///< NOLINT(sw-bool-flag): 스키마 집합체다(XMLFields 가 칸마다 쓴다)
        PROPERTY()
        string _translatorComment;
    };

    namespace
    {
        struct LocalizationProjectInternal
        {
            /** @brief 문서 읽기 오류의 로그 id 입니다. 공개 읽기는 오류를 모두 모아 `ValidationContext::toExpected` 로 돌려준다. */
            static constexpr const utf8* kLogID = "Localization.InvalidDocument";

            /** @brief 원소 표(읽기)와 쓰기가 함께 쓰는 자식 원소의 이름입니다. */
            static constexpr const utf8* kEntriesTag = "entries";
            static constexpr const utf8* kEntryTag   = "entry";
            static constexpr const utf8* kOriginsTag = "origins";

            /** @brief 목록 원소(`<item>`) 하나를 @p inoutList 에 더합니다. */
            [[nodiscard]] static bool readItem( vector<string>& inoutList, const XMLNode& item, ValidationContext& context )
            {
                auto [def, bValid] = XMLFields::readProperties<LocalizationItemDef>( item, context );
                inoutList.push_back( std::move( def._text ) );
                return bValid;
            }

            /** @brief 목록 요소(`<origins><item>…</item></origins>`)를 읽습니다. `<item>` 이 아닌 원소는 `Xml.UnknownElement` 이고 false 입니다. */
            [[nodiscard]] static bool readStringList( const XMLSourceText& source, const XMLNode& listNode, vector<string>& outList, ValidationContext& context )
            {
                using Element                          = XMLElementRow<vector<string>>;
                static constexpr Element kArrElement[] = { Element::of<&readItem>( kXMLItemTag ) };
                outList.clear();
                return XMLElementReadResult::readChildren( outList, listNode, context, kArrElement, source ).isClean();
            }

            /** @brief 표 문서의 루트 @p pRootName 을 문화권 칸과 함께 짓고 항목을 담을 `<entries>` 를 돌려줍니다. */
            static XMLNode appendTableRoot( XMLDocument& document, const utf8* pRootName, const string& culture )
            {
                const XMLNode        root = document.appendRoot( pRootName );
                LocalizationTableDef def;
                def._culture = culture;
                XMLFields::writeProperties( root, def );
                return root.appendChild( kEntriesTag );
            }

            static void writeStringList( const XMLNode& parent, const utf8* pName, const vector<string>& listValue )
            {
                const XMLNode listNode = parent.appendChild( pName );
                for ( const string& value : listValue )
                {
                    (void)listNode.appendChild( kXMLItemTag, string_view{ value } );
                }
            }

            /**
             * @brief 원문 · 번역 표 문서 한 벌을 읽는 문맥입니다(@p TEntry 가 표의 항목 형식).
             * @details 오류는 첫 것에서 멈추지 않고 문맥 하나에 모두 적는다. 오류가 없을 때만 읽은 표를 부르는 쪽에 옮긴다(틀린 파일은 지금 내용을 지킨다).
             */
            template <typename TEntry>
            struct TableReader
            {
                XMLSourceText       _source;
                map<string, TEntry> _mapEntry;
                TEntry              _entry; ///< 읽는 중인 항목

                /** @brief 루트 @p pRootName 의 표 글을 읽습니다. 오류가 없을 때만 @p outCulture · @p outMapEntry 를 바꾼다. */
                [[nodiscard]] static expected<void> load( string_view xmlText, string_view sourceName, const utf8* pRootName, string& outCulture, map<string, TEntry>& outMapEntry )
                {
                    using Element                          = XMLElementRow<TableReader>;
                    static constexpr Element kArrElement[] = { Element::template of<&TableReader::readEntries>( kEntriesTag ).once() };
                    XMLDocument              document;
                    XMLNode                  root;
                    expected<void>           parsed = DataDocumentUtil::parseRootOrError( document, xmlText, sourceName, pRootName, root );
                    if ( parsed.has_value() == false )
                        return parsed;
                    ValidationContext context;
                    TableReader       reader;
                    reader._source        = XMLSourceText{ sourceName, document.getSourceText() };
                    const auto   rootRead = XMLFields::readProperties<LocalizationTableDef>( root, reader._source, context );
                    const string culture  = CultureTable::normalizeCode( rootRead._value._culture );
                    if ( rootRead._bValid && culture.empty() )
                        (void)reader._source.addErrorFormat( context, kLogID, root, "<%#> needs a \"culture\" attribute", pRootName );
                    XMLElementReadResult::readChildren( reader, root, context, kArrElement, reader._source ).relayTo( context );
                    expected<void> read = context.toExpected();
                    if ( read.has_value() )
                    {
                        outCulture  = culture;
                        outMapEntry = std::move( reader._mapEntry );
                    }
                    return read;
                }

                [[nodiscard]] bool readEntries( const XMLNode& entries, ValidationContext& context )
                {
                    using Element                          = XMLElementRow<TableReader>;
                    static constexpr Element kArrElement[] = { Element::template of<&TableReader::readEntry>( kEntryTag ) };
                    return XMLElementReadResult::readChildren( *this, entries, context, kArrElement, _source ).isClean();
                }

                [[nodiscard]] bool readEntry( const XMLNode& entryNode, ValidationContext& context )
                {
                    _entry = TEntry{};
                    string key;
                    if ( readEntryBody( entryNode, key, context ) == false )
                        return false;
                    if ( ContainerUtil::contains( _mapEntry, key ) )
                        return _source.addErrorFormat( context, kLogID, entryNode, "entry '%#' is written twice", key );
                    _mapEntry[key] = std::move( _entry );
                    return true;
                }

                /** @brief 원문 항목의 `<origins>` 입니다. */
                [[nodiscard]] bool readOrigins( const XMLNode& origins, ValidationContext& context ) { return readStringList( _source, origins, _entry._listOrigin, context ); }

                /** @brief 항목 하나의 칸 · 자식을 `_entry` 에 읽고 키를 @p outKey 에 둡니다. 키는 비지 않아야 한다. */
                [[nodiscard]] bool readEntryBody( const XMLNode& entryNode, string& outKey, ValidationContext& context )
                {
                    bool bRead = true;
                    if constexpr ( std::is_same_v<TEntry, SourceTextEntry> )
                    {
                        using Element                        = XMLElementRow<TableReader>;
                        static constexpr Element kArrChild[] = { Element::template of<&TableReader::readOrigins>( kOriginsTag ).once() };
                        bRead                                = XMLElementReadResult::readChildren( *this, entryNode, context, kArrChild, _source ).isClean();
                        auto [def, bProperties]              = XMLFields::readProperties<SourceTextEntryDef>( entryNode, _source, context );
                        _entry._source                       = std::move( def._source );
                        _entry._context                      = std::move( def._context );
                        _entry._comment                      = std::move( def._comment );
                        _entry._maxLength                    = def._maxLength;
                        outKey                               = std::move( def._key );
                        bRead                                = bProperties && bRead;
                    }
                    else
                    {
                        for ( const XMLNode child : entryNode.children() )
                        {
                            bRead = _source.addErrorFormat( context, "Xml.UnknownElement", child, "<%#> has unknown element <%#>", entryNode.getName(), child.getName() );
                        }
                        auto [def, bProperties]   = XMLFields::readProperties<TranslationEntryDef>( entryNode, _source, context );
                        _entry._text              = std::move( def._text );
                        _entry._translatorComment = std::move( def._translatorComment );
                        _entry._bReview           = def._bReview;
                        const bool bHashed        = def._sourceHash.empty() || Hash::tryParseText( def._sourceHash, _entry._sourceHash );
                        if ( bHashed == false )
                            bRead = _source.addErrorFormat( context, kLogID, entryNode, "sourceHash '%#' must be 16 hex digits", def._sourceHash );
                        outKey = std::move( def._key );
                        bRead  = bProperties && bRead;
                    }
                    return bRead && ( outKey.empty() == false || _source.addErrorFormat( context, kLogID, entryNode, "<entry> needs a non-empty key" ) );
                }
            };

            [[nodiscard]] static expected<void> readTextFile( const DiskPath& absolutePath, string& outText )
            {
                if ( FileUtil::readTextFile( absolutePath, outText ).has_value() )
                    return {};
                return unexpected( Error{ Error::Type::NotFound, "cannot read the file", absolutePath.str() } );
            }
        };
    } // namespace

    uint64 SourceTextEntry::computeSourceHash( string_view sourceText )
    {
        const uint64 hash = Hash::compute( sourceText, TextCase::Exact );
        return hash == 0 ? 1u : hash;
    }

    // ------------------------------------------------------------------------------
    // SourceStringTable
    // ------------------------------------------------------------------------------
    expected<void> SourceStringTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return LocalizationProjectInternal::TableReader<SourceTextEntry>::load( xmlText, sourceName, "SourceStringTable", _culture, _mapEntry );
    }

    expected<void> SourceStringTable::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationProjectInternal::readTextFile( absolutePath, text ).and_then( [&]
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string SourceStringTable::saveToString() const
    {
        using Internal = LocalizationProjectInternal;
        XMLDocument   document;
        const XMLNode entries = Internal::appendTableRoot( document, "SourceStringTable", _culture );
        for ( const auto& [key, entry] : _mapEntry )
        {
            const XMLNode      value = entries.appendChild( Internal::kEntryTag );
            SourceTextEntryDef def;
            def._key       = key;
            def._source    = entry._source;
            def._context   = entry._context;
            def._comment   = entry._comment;
            def._maxLength = entry._maxLength;
            XMLFields::writeProperties( value, def );
            if ( entry._listOrigin.empty() == false )
                Internal::writeStringList( value, Internal::kOriginsTag, entry._listOrigin );
        }
        return document.saveToString();
    }

    bool SourceStringTable::saveToFile( const AbsolutePath& absPath ) const
    {
        return engine::EngineScopeUtil::getSubsystem<AssetComposition>().writeAssetText( absPath, saveToString() );
    }

    void SourceStringTable::setCulture( string_view culture )
    {
        _culture = CultureTable::normalizeCode( culture );
    }

    // ------------------------------------------------------------------------------
    // TranslationTable
    // ------------------------------------------------------------------------------
    expected<void> TranslationTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return LocalizationProjectInternal::TableReader<TranslationEntry>::load( xmlText, sourceName, "TranslationTable", _culture, _mapEntry );
    }

    expected<void> TranslationTable::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationProjectInternal::readTextFile( absolutePath, text ).and_then( [&]
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string TranslationTable::saveToString() const
    {
        using Internal = LocalizationProjectInternal;
        XMLDocument   document;
        const XMLNode entries = Internal::appendTableRoot( document, "TranslationTable", _culture );
        for ( const auto& [key, entry] : _mapEntry )
        {
            TranslationEntryDef def;
            def._key  = key;
            def._text = entry._text;
            if ( entry._sourceHash != 0 )
                def._sourceHash = HexUtil::encodeUint64( entry._sourceHash );
            def._bReview           = entry._bReview;
            def._translatorComment = entry._translatorComment;
            XMLFields::writeProperties( entries.appendChild( Internal::kEntryTag ), def );
        }
        return document.saveToString();
    }

    bool TranslationTable::saveToFile( const AbsolutePath& absPath ) const
    {
        return engine::EngineScopeUtil::getSubsystem<AssetComposition>().writeAssetText( absPath, saveToString() );
    }

    TranslationState TranslationTable::computeState( string_view key, const SourceTextEntry* pSource ) const
    {
        const TranslationEntry* pEntry = findEntry( key );
        if ( pEntry == nullptr )
            return TranslationState::Missing;
        if ( pSource == nullptr )
            return TranslationState::Orphan;
        if ( pEntry->_bReview )
            return TranslationState::Review;
        const bool bStale = pEntry->_sourceHash != 0 && pEntry->_sourceHash != SourceTextEntry::computeSourceHash( pSource->_source );
        return bStale ? TranslationState::Stale : TranslationState::Current;
    }

    void TranslationTable::setCulture( string_view culture )
    {
        _culture = CultureTable::normalizeCode( culture );
    }

    // ------------------------------------------------------------------------------
    // LocalizationProject
    // ------------------------------------------------------------------------------
    expected<void> LocalizationProject::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        using Internal = LocalizationProjectInternal;
        XMLDocument    document;
        XMLNode        root;
        expected<void> parsed = DataDocumentUtil::parseRootOrError( document, xmlText, sourceName, "LocalizationProject", root );
        if ( parsed.has_value() == false )
            return parsed;
        // 칸 · 목록 · 규칙의 필수 칸은 스키마가 본다(오류는 모두 context 에 있다). 여기서는 문화권 표기와 목록 사이의 관계만 본다.
        ValidationContext   context;
        const XMLSourceText source{ sourceName, document.getSourceText() };
        LocalizationProject loaded = XMLFields::readProperties<LocalizationProject>( root, source, context )._value;
        loaded._sourceCulture      = CultureTable::normalizeCode( loaded._sourceCulture );
        const bool bFieldMissing   = loaded._name.empty() || loaded._sourceCulture.empty() || loaded._listStringTable.empty();
        if ( bFieldMissing )
            (void)source.addErrorFormat( context, Internal::kLogID, root, "<LocalizationProject> needs \"name\", \"sourceCulture\" and \"stringTables\"" );
        for ( const LocalizationAssetRule& rule : loaded._listAssetRule )
        {
            if ( rule._fileSuffix.empty() || rule._attribute.empty() )
                (void)source.addErrorFormat( context, Internal::kLogID, root, "an asset rule needs files, elements and attribute" );
        }
        for ( string& culture : loaded._listCulture )
        {
            culture = CultureTable::normalizeCode( culture );
        }
        for ( string& culture : loaded._listStagedCulture )
        {
            culture = CultureTable::normalizeCode( culture );
            if ( VectorUtil::contains( loaded._listCulture, culture ) == false )
                (void)source.addErrorFormat( context, Internal::kLogID, root, "staged culture '%#' is not in cultures", culture );
        }
        expected<void> read = context.toExpected();
        if ( read.has_value() )
            *this = std::move( loaded );
        return read;
    }

    expected<void> LocalizationProject::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationProjectInternal::readTextFile( absolutePath, text ).and_then( [&]
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string LocalizationProject::makeSiblingPath( string_view projectPath, string_view fileName )
    {
        return PathUtil::joinPath( PathUtil::getFolderPart( projectPath ), fileName );
    }

    DiskPath LocalizationProject::makeSiblingPath( const DiskPath& projectPath, string_view fileName )
    {
        return projectPath.getParent().join( fileName );
    }

    bool LocalizationProject::isStagedCulture( string_view culture ) const
    {
        const string normalized = CultureTable::normalizeCode( culture );
        return VectorUtil::contains( _listStagedCulture, normalized );
    }

    vector<string> LocalizationProject::collectCookedCultures() const
    {
        vector<string> listCulture;
        listCulture.push_back( _sourceCulture );
        for ( const string& culture : _listStagedCulture )
        {
            VectorUtil::addUnique( listCulture, culture );
        }
        return listCulture;
    }

    string LocalizationProject::makeCookedTablePath( string_view projectPath, string_view culture ) const
    {
        StringBuilder<constant::buffer::kMax256> fileName;
        fileName.appendFormat( "%#.%#%#", _name, CultureTable::normalizeCode( culture ), LocalizationBinaryTable::kExtension );
        return makeSiblingPath( projectPath, fileName.view() );
    }

    string LocalizationProject::makeTranslationPath( string_view projectPath, string_view culture )
    {
        StringBuilder<constant::buffer::kMax256> fileName;
        fileName.appendFormat( "%#%#", CultureTable::normalizeCode( culture ), TranslationTable::kExtension );
        return makeSiblingPath( projectPath, fileName.view() );
    }

    DiskPath LocalizationProject::makeTranslationPath( const DiskPath& projectPath, string_view culture )
    {
        StringBuilder<constant::buffer::kMax256> fileName;
        fileName.appendFormat( "%#%#", CultureTable::normalizeCode( culture ), TranslationTable::kExtension );
        return makeSiblingPath( projectPath, fileName.view() );
    }

    SW_ASSET_TYPE( SourceStringTable, SourceStringTable::kAssetType );
    SW_ASSET_TYPE( TranslationTable, TranslationTable::kAssetType );
    SW_ASSET_TYPE( LocalizationProject, LocalizationProject::kAssetType );
} // namespace sw

#include "LocalizationProject.cpp.gen.inl"
