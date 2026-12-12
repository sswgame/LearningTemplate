#include "pch.h"

#include "Engine/Localization/LocalizationProject.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Localization/CultureInfo.h"
#include "Engine/Localization/LocalizationBinaryTable.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementRow.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <type_traits>

namespace sw
{
    namespace
    {
        struct LocalizationDocumentsInternal
        {
            /** @brief 문서 읽기 오류의 로그 id 입니다. 공개 읽기는 오류를 모두 모아 `ValidationContext::toExpected` 로 돌려준다. */
            static constexpr const utf8* kLogID = "Localization.InvalidDocument";

            /** @brief 목록 원소 요소의 이름입니다. */
            static constexpr const utf8* kItemTag = "item";

            /** @brief 문서 머리의 속성(`culture`)과 자식(`entries`) 이름입니다. */
            static constexpr const utf8* kEntriesTag = "entries";
            static constexpr const utf8* kEntryTag   = "entry";

            /** @brief @p node 에서 난 읽기 오류를 id @p pLogID 와 `경로:줄: 까닭` 으로 @p context 에 적고 false 입니다. */
            template <typename... Args>
            static bool fail( ValidationContext& context, const XMLSourceText& source, const XMLNode& node, const utf8* pLogID, string_view format, Args&&... args )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( format, std::forward<Args>( args )... );
                source.addError( context, pLogID, node, message.view() );
                return false;
            }

            /** @brief @p node 의 속성 가운데 @p listKnown 에 없는 것을 모두 `Xml.UnknownAttribute` 로 알립니다. 이름은 XML 이름 규칙(`hashed_string::matchesWrittenName`)으로 비교한다. */
            static bool validateAttributes( ValidationContext& context, const XMLSourceText& source, const XMLNode& node, std::initializer_list<string_view> listKnown )
            {
                bool bKnown = true;
                for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const utf8* const pName = attribute.getName();
                    if ( VectorUtil::containsIf( listKnown, [pName]( string_view known )
                    { return hashed_string::matchesWrittenName( pName, known ); } ) == false )
                        bKnown = fail( context, source, node, "Xml.UnknownAttribute", "<%#> has unknown attribute '%#'", node.getName(), pName );
                }
                return bKnown;
            }

            /** @brief 글을 파싱해 루트 @p pRootName 을 찾습니다. 구문이 틀리거나 루트가 다르면 더 읽을 것이 없어 바로 그 까닭입니다. */
            [[nodiscard]] static expected<void> parseRoot( XMLDocument& document, string_view xmlText, string_view sourceName, const utf8* pRootName, XMLNode& outRoot )
            {
                if ( XMLReadUtil::parseRoot( document, xmlText, sourceName, pRootName, outRoot ) == XMLRootStatus::Found )
                    return {};
                if ( document.getLastError().empty() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the document is not well-formed XML", document.getLastError() } );
                return unexpected( Error{ ErrorKind::InvalidArgument, "the root element is wrong", sourceName }.appendDetail( ": needs <" ).appendDetail( pRootName ).appendDetail( ">" ) );
            }

            /** @brief 목록 원소(`<item>`) 하나를 @p inoutList 에 더합니다. */
            [[nodiscard]] static bool readItem( vector<string>& inoutList, const XMLNode& item, ValidationContext& )
            {
                inoutList.push_back( string{ item.getText() } );
                return true;
            }

            /** @brief 목록 요소(`<origins><item>…</item></origins>`)를 읽습니다. `<item>` 이 아닌 원소는 `Xml.UnknownElement` 이고 false 입니다. */
            [[nodiscard]] static bool readStringList( const XMLSourceText& source, const XMLNode& listNode, vector<string>& outList, ValidationContext& context )
            {
                using Element                          = XMLElementRow<vector<string>>;
                static constexpr Element kArrElement[] = { Element::of<&readItem>( kItemTag ) };
                outList.clear();
                return XMLElementReadResult::readChildren( outList, listNode, context, kArrElement, source ).isClean();
            }

            /** @brief 경로 목록(`<item>`)을 읽습니다. 글은 참조 글 처리기("DataPath")가 풀고, 풀지 못한 글은 모두 알린다. */
            [[nodiscard]] static bool readPathList( const XMLSourceText& source, const XMLNode& listNode, vector<DataPath>& outList, ValidationContext& context )
            {
                vector<string> listText;
                bool           bRead = readStringList( source, listNode, listText, context );
                outList.clear();
                for ( const string& text : listText )
                {
                    DataPath path;
                    if ( ValueSerializer::parseTextValue( MutableValueAddress{ &path }, hashed_string( "DataPath" ), text, SerializeContext::getDefault( SerializePurpose::Authoring ) ) )
                        outList.push_back( std::move( path ) );
                    else
                        bRead = fail( context, source, listNode, kLogID, "<%#> item '%#' is not a data path", listNode.getName(), text );
                }
                return bRead;
            }

            static void writeStringList( const XMLNode& parent, const utf8* pName, const vector<string>& listValue )
            {
                const XMLNode listNode = parent.appendChild( pName );
                for ( const string& value : listValue )
                {
                    (void)listNode.appendChild( "item", string_view{ value } );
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
                    const expected<void>     parsed = parseRoot( document, xmlText, sourceName, pRootName, root );
                    if ( parsed.has_value() == false )
                        return parsed;
                    ValidationContext context;
                    TableReader       reader;
                    reader._source = XMLSourceText{ sourceName, document.getSourceText() };
                    (void)validateAttributes( context, reader._source, root, { "culture" } );
                    const string culture = CultureTable::normalizeCode( root.getAttributeText( "culture" ) );
                    if ( culture.empty() )
                        (void)fail( context, reader._source, root, kLogID, "<%#> needs a \"culture\" attribute", pRootName );
                    (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, reader._source ); // 오류는 모두 context 에 있다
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
                    if ( _mapEntry.find( key ) != _mapEntry.end() )
                        return fail( context, _source, entryNode, kLogID, "entry '%#' is written twice", key );
                    _mapEntry[key] = std::move( _entry );
                    return true;
                }

                /** @brief 원문 항목의 `<origins>` 입니다. */
                [[nodiscard]] bool readOrigins( const XMLNode& origins, ValidationContext& context ) { return readStringList( _source, origins, _entry._listOrigin, context ); }

                /** @brief 항목 속성을 리플렉션 스키마 @p TDef 로 읽습니다(필수 칸 · 값 꼴 · 모르는 속성은 `XMLFields` 가 본다). 오류는 항목의 줄로 옮긴다. */
                template <typename TDef>
                [[nodiscard]] PropertyReadResult<TDef> readProperties( const XMLNode& entryNode, ValidationContext& context ) const
                {
                    ValidationContext        issues;
                    PropertyReadResult<TDef> result = XMLFields::readProperties<TDef>( entryNode, issues );
                    _source.addIssues( context, entryNode, issues );
                    return result;
                }

                /** @brief 항목 하나의 칸 · 자식을 `_entry` 에 읽고 키를 @p outKey 에 둡니다. 키는 비지 않아야 한다. */
                [[nodiscard]] bool readEntryBody( const XMLNode& entryNode, string& outKey, ValidationContext& context )
                {
                    bool bRead = true;
                    if constexpr ( std::is_same_v<TEntry, SourceTextEntry> )
                    {
                        using Element                        = XMLElementRow<TableReader>;
                        static constexpr Element kArrChild[] = { Element::template of<&TableReader::readOrigins>( "origins" ).once() };
                        bRead                                = XMLElementReadResult::readChildren( *this, entryNode, context, kArrChild, _source ).isClean();
                        auto [def, bProperties]              = readProperties<SourceTextEntryDef>( entryNode, context );
                        _entry._source                       = std::move( def._source );
                        _entry._context                      = std::move( def._context );
                        _entry._comment                      = std::move( def._comment );
                        _entry._maxLength                    = def._maxLength;
                        outKey                               = std::move( def._key );
                        bRead                                = bProperties && bRead;
                    }
                    else
                    {
                        for ( XMLNode child = entryNode.findChild(); child.isValid(); child = child.findNextSibling() )
                        {
                            bRead = fail( context, _source, child, "Xml.UnknownElement", "<%#> has unknown element <%#>", entryNode.getName(), child.getName() );
                        }
                        auto [def, bProperties]   = readProperties<TranslationEntryDef>( entryNode, context );
                        _entry._text              = std::move( def._text );
                        _entry._translatorComment = std::move( def._translatorComment );
                        _entry._bReview           = def._bReview;
                        const bool bHashed        = def._sourceHash.empty() || Hash::tryParseText( def._sourceHash, _entry._sourceHash );
                        if ( bHashed == false )
                            bRead = fail( context, _source, entryNode, kLogID, "sourceHash '%#' must be 16 hex digits", def._sourceHash );
                        outKey = std::move( def._key );
                        bRead  = bProperties && bRead;
                    }
                    return bRead && ( outKey.empty() == false || fail( context, _source, entryNode, kLogID, "<entry> needs a non-empty key" ) );
                }
            };

            /** @brief 프로젝트 문서 한 벌을 읽는 문맥입니다. 오류가 없을 때만 부르는 쪽이 `_project` 를 옮긴다. */
            struct ProjectReader
            {
                XMLSourceText         _source;
                LocalizationProject   _project;
                LocalizationAssetRule _rule; ///< 읽는 중인 에셋 규칙

                template <vector<string> LocalizationProject::* pList>
                [[nodiscard]] bool readList( const XMLNode& listNode, ValidationContext& context )
                {
                    return readStringList( _source, listNode, _project.*pList, context );
                }
                template <vector<DataPath> LocalizationProject::* pList>
                [[nodiscard]] bool readPaths( const XMLNode& listNode, ValidationContext& context )
                {
                    return readPathList( _source, listNode, _project.*pList, context );
                }

                [[nodiscard]] bool readAssetRules( const XMLNode& rules, ValidationContext& context )
                {
                    using Element                          = XMLElementRow<ProjectReader>;
                    static constexpr Element kArrElement[] = { Element::of<&ProjectReader::readAssetRule>( "rule" ) };
                    return XMLElementReadResult::readChildren( *this, rules, context, kArrElement, _source ).isClean();
                }

                [[nodiscard]] bool readRuleElements( const XMLNode& elements, ValidationContext& context ) { return readStringList( _source, elements, _rule._listElement, context ); }

                [[nodiscard]] bool readAssetRule( const XMLNode& ruleNode, ValidationContext& context )
                {
                    using Element                                   = XMLElementRow<ProjectReader>;
                    static constexpr Element kArrElement[]          = { Element::of<&ProjectReader::readRuleElements>( "elements" ).once() };
                    _rule                                           = LocalizationAssetRule{};
                    const bool bAttributes                          = validateAttributes( context, _source, ruleNode, { "files", "attribute", "kind", "context" } );
                    const bool bChildren                            = XMLElementReadResult::readChildren( *this, ruleNode, context, kArrElement, _source ).isClean();
                    _rule._fileSuffix                               = string{ ruleNode.getAttributeText( "files" ) };
                    _rule._attribute                                = string{ ruleNode.getAttributeText( "attribute" ) };
                    _rule._context                                  = string{ ruleNode.getAttributeText( "context" ) };
                    const optional<LocalizationAssetValueKind> kind = tryParseEnum<LocalizationAssetValueKind>( ruleNode.getAttributeText( "kind" ) );
                    _rule._kind                                     = kind.value_or( LocalizationAssetValueKind::Text );
                    const bool bFieldMissing                        = _rule._fileSuffix.empty() || _rule._attribute.empty() || _rule._listElement.empty();
                    if ( kind.has_value() == false || bFieldMissing )
                        return fail( context, _source, ruleNode, kLogID, "an asset rule needs files, elements, attribute and kind (Text | Key)" );
                    if ( bAttributes == false || bChildren == false )
                        return false;
                    _project._listAssetRule.push_back( std::move( _rule ) );
                    return true;
                }
            };

            [[nodiscard]] static expected<void> readTextFile( const DiskPath& absolutePath, string& outText )
            {
                if ( FileUtil::readTextFile( absolutePath, outText ).has_value() )
                    return {};
                return unexpected( Error{ ErrorKind::NotFound, "cannot read the file", absolutePath.str() } );
            }

            [[nodiscard]] static bool writeWithIdentityHeader( const AbsolutePath& absolutePath, const string& text )
            {
                // 정체성 머리는 문서 밖의 처리 지시라 다시 쓴 글에 없다. 있던 머리는 옮기고 새 파일은 새 GUID 를 받는다.
                return AssetIdentityRules::getProjectRules().writeHeaderText( absolutePath, text );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint64 SourceTextEntry::computeSourceHash( string_view sourceText )
    {
        const uint64 hash = Hash::compute( sourceText, TextCase::Exact );
        return hash == 0 ? 1u : hash;
    }

    string SourceTextEntry::makeFullKey( string_view textNamespace, string_view key )
    {
        if ( textNamespace.empty() )
            return string( key );
        string fullKey( textNamespace );
        fullKey.push_back( '.' );
        fullKey.append( key );
        return fullKey;
    }

    // ------------------------------------------------------------------------------
    // SourceStringTable
    // ------------------------------------------------------------------------------
    expected<void> SourceStringTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return LocalizationDocumentsInternal::TableReader<SourceTextEntry>::load( xmlText, sourceName, "SourceStringTable", _culture, _mapEntry );
    }

    expected<void> SourceStringTable::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationDocumentsInternal::readTextFile( absolutePath, text ).and_then( [&]()
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string SourceStringTable::saveToString() const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( "SourceStringTable" );
        root.appendAttribute( "culture", string_view{ _culture } );
        const XMLNode entries = root.appendChild( "entries" );
        for ( const auto& [key, entry] : _mapEntry )
        {
            const XMLNode value = entries.appendChild( "entry" );
            value.appendAttribute( "key", string_view{ key } );
            value.appendAttribute( "source", string_view{ entry._source } );
            if ( entry._context.empty() == false )
                value.appendAttribute( "context", string_view{ entry._context } );
            if ( entry._comment.empty() == false )
                value.appendAttribute( "comment", string_view{ entry._comment } );
            if ( entry._maxLength != 0 )
                value.appendAttribute( "maxLength", entry._maxLength );
            if ( entry._listOrigin.empty() == false )
                LocalizationDocumentsInternal::writeStringList( value, "origins", entry._listOrigin );
        }
        return document.saveToString();
    }

    bool SourceStringTable::saveToFile( const AbsolutePath& absPath ) const
    {
        return LocalizationDocumentsInternal::writeWithIdentityHeader( absPath, saveToString() );
    }

    const SourceTextEntry* SourceStringTable::findEntry( string_view key ) const
    {
        const auto it = _mapEntry.find( string( key ) );
        return it != _mapEntry.end() ? &it->second : nullptr;
    }

    SourceTextEntry& SourceStringTable::getOrCreateEntry( string_view key )
    {
        return _mapEntry[string( key )];
    }

    bool SourceStringTable::removeEntry( string_view key )
    {
        return _mapEntry.erase( string( key ) ) > 0;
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
        return LocalizationDocumentsInternal::TableReader<TranslationEntry>::load( xmlText, sourceName, "TranslationTable", _culture, _mapEntry );
    }

    expected<void> TranslationTable::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationDocumentsInternal::readTextFile( absolutePath, text ).and_then( [&]()
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string TranslationTable::saveToString() const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( "TranslationTable" );
        root.appendAttribute( "culture", string_view{ _culture } );
        const XMLNode entries = root.appendChild( "entries" );
        for ( const auto& [key, entry] : _mapEntry )
        {
            const XMLNode value = entries.appendChild( "entry" );
            value.appendAttribute( "key", string_view{ key } );
            value.appendAttribute( "text", string_view{ entry._text } );
            if ( entry._sourceHash != 0 )
                value.appendAttribute( "sourceHash", string_view{ HexUtil::encodeUint64( entry._sourceHash ) } );
            if ( entry._bReview )
                value.appendAttribute( "review", string_view{ "true" } );
            if ( entry._translatorComment.empty() == false )
                value.appendAttribute( "translatorComment", string_view{ entry._translatorComment } );
        }
        return document.saveToString();
    }

    bool TranslationTable::saveToFile( const AbsolutePath& absPath ) const
    {
        return LocalizationDocumentsInternal::writeWithIdentityHeader( absPath, saveToString() );
    }

    const TranslationEntry* TranslationTable::findEntry( string_view key ) const
    {
        const auto it = _mapEntry.find( string( key ) );
        return it != _mapEntry.end() ? &it->second : nullptr;
    }

    TranslationEntry& TranslationTable::getOrCreateEntry( string_view key )
    {
        return _mapEntry[string( key )];
    }

    bool TranslationTable::removeEntry( string_view key )
    {
        return _mapEntry.erase( string( key ) ) > 0;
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
        using Internal                         = LocalizationDocumentsInternal;
        using Reader                           = Internal::ProjectReader;
        using Element                          = XMLElementRow<Reader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Reader::readList<&LocalizationProject::_listCulture>>( "cultures" ).once(),
            Element::of<&Reader::readList<&LocalizationProject::_listStagedCulture>>( "stagedCultures" ).once(),
            Element::of<&Reader::readList<&LocalizationProject::_listStringTable>>( "stringTables" ).once(),
            Element::of<&Reader::readList<&LocalizationProject::_listCodeRoot>>( "codeRoots" ).once(),
            Element::of<&Reader::readPaths<&LocalizationProject::_listAssetRoot>>( "assetRoots" ).once(),
            Element::of<&Reader::readPaths<&LocalizationProject::_listDependency>>( "dependencies" ).once(),
            Element::of<&Reader::readAssetRules>( "assetRules" ).once(),
        };
        XMLDocument          document;
        XMLNode              root;
        const expected<void> parsed = Internal::parseRoot( document, xmlText, sourceName, "LocalizationProject", root );
        if ( parsed.has_value() == false )
            return parsed;
        ValidationContext context;
        Reader            reader;
        reader._source = XMLSourceText{ sourceName, document.getSourceText() };
        (void)Internal::validateAttributes( context, reader._source, root, { "name", "sourceCulture" } );
        (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, reader._source ); // 오류는 모두 context 에 있다

        LocalizationProject& loaded = reader._project;
        loaded._name                = string{ root.getAttributeText( "name" ) };
        loaded._sourceCulture       = CultureTable::normalizeCode( root.getAttributeText( "sourceCulture" ) );
        const bool bFieldMissing    = loaded._name.empty() || loaded._sourceCulture.empty() || loaded._listStringTable.empty();
        if ( bFieldMissing )
            (void)Internal::fail( context, reader._source, root, Internal::kLogID, "<LocalizationProject> needs \"name\", \"sourceCulture\" and \"stringTables\"" );
        for ( string& culture : loaded._listCulture )
        {
            culture = CultureTable::normalizeCode( culture );
        }
        const XMLNode stagedNode = root.findChild( "stagedCultures" );
        for ( string& culture : loaded._listStagedCulture )
        {
            culture = CultureTable::normalizeCode( culture );
            if ( VectorUtil::contains( loaded._listCulture, culture ) == false )
                (void)Internal::fail( context, reader._source, stagedNode, Internal::kLogID, "staged culture '%#' is not in cultures", culture );
        }
        expected<void> read = context.toExpected();
        if ( read.has_value() )
            *this = std::move( loaded );
        return read;
    }

    expected<void> LocalizationProject::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        return LocalizationDocumentsInternal::readTextFile( absolutePath, text ).and_then( [&]()
        { return loadFromDetachedText( text, absolutePath.str() ); } );
    }

    string LocalizationProject::makeSiblingPath( string_view projectPath, string_view fileName )
    {
        return PathText::joinPath( PathText::getFolderPart( projectPath ), fileName );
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
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( SourceStringTable, SourceStringTable::kAssetType );
    SW_ASSET_TYPE( TranslationTable, TranslationTable::kAssetType );
    SW_ASSET_TYPE( LocalizationProject, LocalizationProject::kAssetType );
} // namespace sw
