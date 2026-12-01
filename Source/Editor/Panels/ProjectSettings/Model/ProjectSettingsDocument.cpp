#include "pch.h"

#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsDocument.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/DocumentEditSpan.h"

#include "Engine/Reflection/PropertyEditorMetadata.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    namespace
    {
        struct ProjectSettingsDocumentInternal
        {
            /** @brief 요소 모드가 파일에 넣는 요소의 들여쓰기 한 단계입니다(팩 `gamesettings.xml` 이 공백 둘이다). */
            static constexpr string_view kIndent = "  ";

            static string makePath( const string& prefix, const string& key )
            {
                if ( prefix.empty() )
                    return key;
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                pathBuilder.appendFormat( "%#.%#", prefix, key );
                return string( pathBuilder.view() );
            }

            /** @brief 구조체 칸처럼 안으로 들어가 볼 값이면 true 입니다(`ConfigSubsystem::collectEqualKeys` 와 같은 규칙 — 비어 있지 않은 오브젝트). */
            static bool isNestedObject( const JSONValue& value )
            {
                return value.isObject() && value.getMemberNames().empty() == false;
            }

            /** @brief @p source 에서 @p uniqueEqual 에 포함된 경로를 뺀 말단의 수입니다. */
            static uint32 countKept( const JSONValue& source, const string& prefix, const unordered_set<string>& uniqueEqual )
            {
                uint32 keptCount{ 0 };
                for ( const string& key : source.getMemberNames() )
                {
                    const string path = makePath( prefix, key );
                    if ( ContainerUtil::contains( uniqueEqual, path ) )
                        continue;
                    const JSONValue child = source.get( key );
                    keptCount += isNestedObject( child ) ? countKept( child, path, uniqueEqual ) : 1u;
                }
                return keptCount;
            }

            /**
             * @brief @p source 의 말단을 @p destination 으로 옮기되 @p uniqueEqual 에 포함된 경로는 뺍니다.
             * @details 말단이 하나도 남지 않는 구조체 필드는 만들지 않는다. JSONValue 핸들은 형제를 더하면 무효가 되므로, 필드 하나를 다 채운 뒤에 다음 필드를 받는다.
             */
            static void copyDifference( const JSONValue& source, const JSONValue& destination, const string& prefix, const unordered_set<string>& uniqueEqual )
            {
                for ( const string& key : source.getMemberNames() )
                {
                    const string path = makePath( prefix, key );
                    if ( ContainerUtil::contains( uniqueEqual, path ) )
                        continue;
                    const JSONValue child = source.get( key );
                    if ( isNestedObject( child ) )
                    {
                        if ( countKept( child, path, uniqueEqual ) == 0 )
                            continue;
                        const JSONValue nested = destination.set( key );
                        nested.setObject();
                        copyDifference( child, nested, path, uniqueEqual );
                        continue;
                    }
                    destination.set( key ).assignFrom( child );
                }
            }

            /** @brief 요소의 속성과 자식 수입니다(요소 모드의 "기본값과 다른 키" — 맵 항목은 자식 하나로 센다). */
            static uint32 countElementKeys( const XMLNode& element )
            {
                uint32 keyCount{ 0 };
                for ( XMLAttribute attr = element.getFirstAttribute(); attr.isValid(); attr = attr.getNext() )
                {
                    ++keyCount;
                }
                for ( XMLNode child = element.findChild(); child.isValid(); child = child.findNextSibling() )
                {
                    ++keyCount;
                }
                return keyCount;
            }

            /** @brief @p elementText(`XMLNode::toString`)를 루트 바로 아래 깊이로 들여 씁니다 — 줄 끝은 @p newline, 탭 한 단계는 `kIndent` 입니다. */
            static string indentElement( string_view elementText, string_view newline )
            {
                const string_view trimmed = StringUtil::trim( elementText );
                string            result;
                size_t            lineStart{ 0 };
                while ( lineStart <= trimmed.size() )
                {
                    const size_t lineBreak = trimmed.find( '\n', lineStart );
                    const size_t lineEnd   = lineBreak == string_view::npos ? trimmed.size() : lineBreak;
                    string_view  line      = trimmed.substr( lineStart, lineEnd - lineStart );
                    if ( line.empty() == false && line.back() == '\r' )
                        line.remove_suffix( 1 );
                    if ( lineStart > 0 )
                    {
                        result += newline;
                        result += kIndent;
                    }
                    size_t tabCount{ 0 };
                    while ( tabCount < line.size() && line[tabCount] == '\t' )
                    {
                        result += kIndent;
                        ++tabCount;
                    }
                    result += line.substr( tabCount );
                    if ( lineBreak == string_view::npos )
                        break;
                    lineStart = lineBreak + 1;
                }
                return result;
            }

            /**
             * @brief @p fileText 에서 @p element 의 글 범위 [outBegin, outEnd) 를 찾습니다. 위치를 모르면 false 입니다.
             * @details 시작은 파서가 아는 원문 위치에서 `<` 로 거슬러 간다. 끝은 시작 태그가 `/>` 로 닫히면 거기, 아니면 같은 이름의 닫는 태그다.
             */
            [[nodiscard]] static bool findElementRange( string_view fileText, const XMLNode& element, string_view elementName, size_t& outBegin, size_t& outEnd )
            {
                const optional<size_t> offset = element.getSourceOffset();
                if ( offset.has_value() == false || *offset >= fileText.size() )
                    return false;
                const size_t begin = fileText.rfind( '<', *offset );
                if ( begin == string_view::npos )
                    return false;
                const size_t tagEnd = fileText.find( '>', begin );
                if ( tagEnd == string_view::npos )
                    return false;
                outBegin = begin;
                if ( fileText[tagEnd - 1] == '/' )
                {
                    outEnd = tagEnd + 1;
                    return true;
                }
                string closeTag( "</" );
                closeTag.append( elementName );
                closeTag.append( ">" );
                const size_t close = fileText.find( closeTag, tagEnd );
                if ( close == string_view::npos )
                    return false;
                outEnd = close + closeTag.size();
                return true;
            }

            /**
             * @brief @p fileText 의 루트 아래 @p elementName 요소를 @p elementText 로 바꾼 글을 만듭니다. 요소가 없으면 루트 시작 태그 바로 뒤에 넣습니다.
             * @return 파일을 읽지 못했거나 위치를 찾지 못하면 false 입니다.
             */
            static bool spliceElement( string_view fileText, string_view elementName, string_view elementText, string& outText )
            {
                XMLDocument document;
                if ( document.parse( fileText ) == false )
                    return false;
                const XMLNode root = document.getRoot();
                if ( root.isValid() == false )
                    return false;
                const string_view newline  = fileText.find( "\r\n" ) != string_view::npos ? string_view( "\r\n" ) : string_view( "\n" );
                const string      indented = indentElement( elementText, newline );
                const string      name( elementName );
                const XMLNode     existing = root.findChild( name.c_str() );
                size_t            begin{ 0 };
                size_t            end{ 0 };
                if ( existing.isValid() )
                {
                    if ( findElementRange( fileText, existing, elementName, begin, end ) == false )
                        return false;
                    outText.assign( fileText.substr( 0, begin ) );
                    outText.append( indented );
                    outText.append( fileText.substr( end ) );
                    return true;
                }
                // 요소가 없다 — 루트 시작 태그 바로 뒤 줄에 넣는다.
                size_t rootEnd{ 0 };
                if ( findElementRange( fileText, root, root.getName(), begin, rootEnd ) == false )
                    return false;
                const size_t rootTagEnd = fileText.find( '>', begin ) + 1;
                outText.assign( fileText.substr( 0, rootTagEnd ) );
                outText.append( newline );
                outText.append( kIndent );
                outText.append( indented );
                outText.append( fileText.substr( rootTagEnd ) );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    ProjectSettingsDocument::ProjectSettingsDocument( CommandStack& stack, InteractionDelegate readInteraction )
        : _pType{ nullptr }
        , _current{}
        , _default{}
        , _path{}
        , _elementName{}
        , _state{ stack }
        , _pEditSpan{ make_unique<DocumentEditSpan>() }
        , _readInteraction{ std::move( readInteraction ) }
        , _pEditRecorder{ make_unique<DocumentEditRecorder>( SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view label )
    { notifyEdited( label ); } ) ) }
        , _onUndoApplied{}
        , _readResult{ ReadResult::Missing }
    {
        SW_ASSERT( _readInteraction.isBound() );
        _state.bind( SW_DELEGATE_LAMBDA( EditorDocumentState<string>::CaptureDelegate, [this]()
        { return captureText(); } ),
                     SW_DELEGATE_LAMBDA( EditorDocumentState<string>::ApplyDelegate, [this]( const string& text )
        {
            // 넣은 글이 다음 편집의 "전" 이다. 넣지 못했으면 지금 기준을 두고 쥔 구간만 버린다.
            _pEditSpan->resetBaseline( applyText( text ) ? string{ text } : string{ _pEditSpan->getBaseline() } );
            if ( _onUndoApplied.isBound() )
                _onUndoApplied();
        } ) );
    }

    ProjectSettingsDocument::~ProjectSettingsDocument()
    {
        shutdown();
    }

    ReadResult ProjectSettingsDocument::open( const TypeInfo& type, const DiskPath& absolutePath, string_view elementName )
    {
        shutdown();
        _pType       = &type;
        _path        = absolutePath;
        _elementName = string( elementName );
        _current     = ReflectedInstance::create( type );
        _default     = ReflectedInstance::create( type );
        if ( _current.isValid() == false || _default.isValid() == false )
        {
            SW_LOG_ERROR_ID( "ProjectSettings.ProjectSettingsNoDefault", "Project settings: %# has no default constructor in the reflection table", type._name.c_str() );
            shutdown();
            _readResult = ReadResult::Invalid;
            return _readResult;
        }
        return revert();
    }

    void ProjectSettingsDocument::shutdown()
    {
        _current.reset();
        _default.reset();
        _pType      = nullptr;
        _readResult = ReadResult::Missing;
        _path       = {};
        _elementName.clear();
        resetEditState();
    }

    void ProjectSettingsDocument::resetEditState()
    {
        _state.reset( makeDifferenceText() );
        _pEditSpan->resetBaseline( captureText() );
    }

    bool ProjectSettingsDocument::isUnsaved() const
    {
        return _current.isValid() && ( _state.isUnsaved() || _pEditSpan->isHolding() ); // 쥔 구간은 놓을 때 단계가 된다 — 그동안도 미저장이다
    }

    void ProjectSettingsDocument::recordEdited( string_view label )
    {
        _pEditRecorder->notifyEdited( label );
    }

    void ProjectSettingsDocument::notifyEdited( string_view label )
    {
        if ( _current.isValid() == false )
            return;
        const optional<DocumentEdit> edit = _pEditSpan->notifyEdited( label, _readInteraction(), [this]()
        { return captureText(); } );
        if ( edit.has_value() )
            pushEdit( *edit );
    }

    void ProjectSettingsDocument::flushEdit()
    {
        if ( _pEditSpan->isHolding() == false || _readInteraction() == EditInteraction::Continuous )
            return;
        const optional<DocumentEdit> edit = _pEditSpan->finish( captureText() );
        if ( edit.has_value() )
            pushEdit( *edit );
    }

    void ProjectSettingsDocument::pushEdit( const DocumentEdit& edit )
    {
        (void)_state.record( *edit._pBefore, {}, edit._label );
    }

    ReadResult ProjectSettingsDocument::readInto( void* pInstance, string_view fileText ) const
    {
        if ( isElementMode() == false )
            return ConfigSubsystem::readConfigJSON( pInstance, *_pType, fileText, _path.c_str() ) ? ReadResult::Read : ReadResult::Invalid;
        XMLDocument document;
        if ( document.parse( fileText, _path.str() ) == false || document.getRoot().isValid() == false )
        {
            SW_LOG_ERROR_ID( "ProjectSettings.ProjectSettingsNotXML", "Project settings: %# is not XML - %#", _path.c_str(), document.getLastError().c_str() );
            return ReadResult::Invalid;
        }
        const XMLNode element = document.getRoot().findChild( _elementName.c_str() );
        if ( element.isValid() == false )
            return ReadResult::Missing;
        return ConfigSubsystem::readConfigXMLElement( pInstance, *_pType, element, _path.c_str() ) ? ReadResult::Read : ReadResult::Invalid;
    }

    ReadResult ProjectSettingsDocument::revert()
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return ReadResult::Invalid;
        if ( FileUtil::isRegularFile( _path ) == false )
        {
            replaceWithDefault();
            _readResult = ReadResult::Missing;
            resetEditState();
            return _readResult;
        }
        string fileText;
        if ( FileUtil::readTextFile( _path, fileText ).has_value() == false )
        {
            _readResult = ReadResult::Invalid;
            return _readResult;
        }
        // 새 인스턴스에 읽어 성공했을 때만 바꾼다 — 틀린 파일이 현재 편집을 반쯤 덮지 않게.
        ReflectedInstance fresh = ReflectedInstance::create( *_pType );
        if ( fresh.isValid() == false )
        {
            _readResult = ReadResult::Invalid;
            return _readResult;
        }
        const ReadResult result = readInto( fresh.get(), fileText );
        if ( result != ReadResult::Read )
        {
            // 요소 모드에서 요소가 없으면 기본값으로 시작한다 — 저장하면 그 요소를 넣는다.
            if ( result == ReadResult::Missing )
                replaceWithDefault();
            _readResult = result;
            resetEditState();
            return _readResult;
        }
        _current    = std::move( fresh );
        _readResult = ReadResult::Read;
        resetEditState();
        return _readResult;
    }

    bool ProjectSettingsDocument::isBaseLayer() const
    {
        return _pType != nullptr && _pType->_metadata->getEditor().findCustomMeta( hashed_string( kBaseLayerMeta ) ) != nullptr;
    }

    void ProjectSettingsDocument::resetToDefault()
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return;
        // 바탕 층은 값의 원본이 파일이다 — 기본값으로 되돌리기는 파일 값으로 되돌리기다(헤더의 형식은 값이 아니다).
        const bool bRevertToFile = isBaseLayer() && FileUtil::isRegularFile( _path );
        if ( bRevertToFile )
        {
            (void)revert(); // 읽지 못하면 revert 가 상태를 Invalid 로 남기고 저장을 막는다
            return;
        }
        (void)_pEditRecorder->edit( "Reset to Default", [this]()
        {
            replaceWithDefault();
            return true; // 같은 글이면 창구가 단계를 올리지 않는다
        } );
    }

    void ProjectSettingsDocument::replaceWithDefault()
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return;
        ReflectedInstance fresh = ReflectedInstance::create( *_pType );
        if ( fresh.isValid() == false )
            return;
        _current = std::move( fresh );
        // 읽지 못한 파일은 기본값으로 덮어 고치라는 뜻이다 — 저장을 막던 상태를 해제한다.
        if ( _readResult == ReadResult::Invalid )
            _readResult = ReadResult::Missing;
    }

    string ProjectSettingsDocument::captureText() const
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return {};
        return JSONSerializer::serialize( _current.get(), *_pType ).value_or( string{} ); // 글로 못 쓰는 값(잘못된 UTF-8)은 기록하지 않는다 — 저장 길이 오류로 알린다
    }

    bool ProjectSettingsDocument::applyText( string_view text )
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return false;
        // 새 인스턴스에 읽어 성공했을 때만 바꾼다(`revert` 와 같다). 범위 밖 값은 편집하던 값 그대로라 거절하지 않는다 — 저장이 거절한다.
        ReflectedInstance         fresh = ReflectedInstance::create( *_pType );
        vector<SchemaOrphanValue> listOrphan; // 편집 중에 써 둔 글이라 orphan 은 버린다
        if ( fresh.isValid() == false || JSONSerializer::deserialize( fresh.get(), *_pType, text, SerializeReadOptions::soft( listOrphan ) )._result == SerializeReadResult::NotParsed )
            return false;
        _current = std::move( fresh );
        return true;
    }

    string ProjectSettingsDocument::makeDifferenceText() const
    {
        return tryMakeDifferenceText().value_or( string{} ); // 보이기 · 비교용 — 못 만들면 빈 글(저장 길은 tryMakeDifferenceText 의 오류를 본다)
    }

    expected<string> ProjectSettingsDocument::tryMakeDifferenceText() const
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the document is not open" } );
        return isElementMode() ? makeDifferenceElement() : makeDifferenceJSON();
    }

    bool ProjectSettingsDocument::restoreDifferenceText( string_view differenceText )
    {
        if ( _pType == nullptr || _current.isValid() == false )
            return false;
        ReflectedInstance fresh = ReflectedInstance::create( *_pType );
        if ( fresh.isValid() == false )
            return false;
        if ( isElementMode() )
        {
            XMLDocument document; // 차이 글은 파일이 아니라 그 요소 하나다
            if ( document.parse( differenceText, _path.str() ) == false || document.getRoot().isValid() == false ||
                 ConfigSubsystem::readConfigXMLElement( fresh.get(), *_pType, document.getRoot(), _path.c_str() ) == false )
                return false;
        }
        else if ( ConfigSubsystem::readConfigJSON( fresh.get(), *_pType, differenceText, _path.c_str() ) == false )
        {
            return false;
        }
        _current = std::move( fresh );
        // 갈아 끼운 값의 되돌리기 단계는 남지 않는다. 저장 기준은 디스크 글 그대로라 그와 다른 사본이면 다음 저장까지 미저장이다(표 문서 `restoreText` 와 같다).
        _state.reset( string{ _state.getSaved() } );
        _pEditSpan->resetBaseline( captureText() );
        if ( makeDifferenceText() != _state.getSaved() )
            _state.markUnsaved();
        return true;
    }

    expected<string> ProjectSettingsDocument::makeDifferenceJSON() const
    {
        const expected<string> serialized = JSONSerializer::serialize( _current.get(), *_pType );
        if ( serialized.has_value() == false )
            return unexpected( serialized.error() );
        const string& fullText = *serialized;
        JSONDocument  fullDocument;
        if ( fullDocument.parse( fullText ) == false || fullDocument.getRoot().isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the serialized settings are not a JSON object" } );
        // 바탕 층(`ConfigBaseLayer`)은 파일이 값의 원본이라 모든 키를 쓴다(언리얼 `BaseEngine.ini` 와 같은 층).
        if ( isBaseLayer() )
            return fullDocument.dump( 4 );
        vector<string> listEqual;
        if ( _default.isValid() && ConfigSubsystem::collectEqualKeys( _current.get(), _default.get(), *_pType, fullText, listEqual ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the settings and their defaults could not be compared (a serialized text did not parse)" } );
        unordered_set<string> uniqueEqual; // 칸마다 같은 경로 목록을 훑지 않는다(맵 칸이 늘면 칸 수의 제곱)
        uniqueEqual.reserve( listEqual.size() );
        for ( const string& path : listEqual )
        {
            uniqueEqual.insert( path );
        }
        JSONDocument    document;
        const JSONValue root = document.makeObject();
        ProjectSettingsDocumentInternal::copyDifference( fullDocument.getRoot(), root, string(), uniqueEqual );
        return document.dump( 4 );
    }

    expected<string> ProjectSettingsDocument::makeDifferenceElement() const
    {
        // 지금 값과 기본값을 같은 직렬화기로 쓰고, 기본값과 글이 같은 속성 · 자식을 뺀다(JSON 쪽 `collectEqualKeys` 와 같은 규칙).
        XMLDocument current;
        XMLDocument defaults;
        if ( current.parse( XMLSerializer::serialize( _current.get(), *_pType ) ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the serialized settings are not valid XML" } );
        const bool    bHasDefault = _default.isValid() && defaults.parse( XMLSerializer::serialize( _default.get(), *_pType ) );
        const XMLNode currentRoot = current.getRoot();
        const XMLNode defaultRoot = bHasDefault ? defaults.getRoot() : XMLNode{};
        XMLDocument   difference;
        const XMLNode element = difference.appendRoot( _elementName.c_str() );
        for ( XMLAttribute attr = currentRoot.getFirstAttribute(); attr.isValid(); attr = attr.getNext() )
        {
            const utf8* pDefaultValue = defaultRoot.isValid() ? defaultRoot.findAttribute( attr.getName() ) : nullptr;
            if ( pDefaultValue != nullptr && StringUtil::equals( pDefaultValue, attr.getValue() ) )
                continue;
            element.appendAttribute( attr.getName(), attr.getValue() );
        }
        for ( XMLNode child = currentRoot.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            const XMLNode defaultChild = defaultRoot.isValid() ? defaultRoot.findChild( child.getName() ) : XMLNode{};
            if ( defaultChild.isValid() && defaultChild.toString() == child.toString() )
                continue;
            (void)element.appendClone( child );
        }
        return element.toString();
    }

    uint32 ProjectSettingsDocument::countNonDefaultKeys() const
    {
        const expected<string> difference = tryMakeDifferenceText();
        if ( difference.has_value() == false )
            return 0;
        const string& text = *difference;
        if ( isElementMode() )
        {
            XMLDocument element;
            if ( element.parse( text ) == false || element.getRoot().isValid() == false )
                return 0;
            return ProjectSettingsDocumentInternal::countElementKeys( element.getRoot() );
        }
        JSONDocument document;
        if ( document.parse( text ) == false || document.getRoot().isObject() == false )
            return 0;
        return ProjectSettingsDocumentInternal::countKept( document.getRoot(), string(), unordered_set<string>{} );
    }

    AssetWriteResult ProjectSettingsDocument::saveElement( AssetWriter& writer, const string& elementText ) const
    {
        // 요소는 남의 파일(팩 gamesettings.xml) 안에 산다 — 파일을 만들지 않는다.
        string fileText;
        if ( FileUtil::readOptionalTextFile( _path, fileText ) != ReadResult::Read )
        {
            SW_LOG_WARNING_ID( "ProjectSettings.ProjectSettingsMissingElement", "Project settings: %# is missing - the <%#> element lives in that file", _path.c_str(), _elementName.c_str() );
            return AssetWriteResult::Failed;
        }
        // 쓸 요소가 다음 기동에서 읽히는지 먼저 본다 — 필수 필드가 빠진 요소(Reset to Default 뒤)는 쓰지 않는다.
        const ReflectedInstance check = ReflectedInstance::create( *_pType );
        if ( check.isValid() == false )
            return AssetWriteResult::Failed;
        XMLDocument elementDocument;
        const bool  bParsed   = elementDocument.parse( elementText, _path.str() );
        const bool  bReadable = bParsed && ConfigSubsystem::readConfigXMLElement( check.get(), *_pType, elementDocument.getRoot( _elementName.c_str() ), _path.c_str() );
        if ( bReadable == false )
        {
            SW_LOG_WARNING_ID( "ProjectSettings.ProjectSettingsEditedWould", "Project settings: the edited <%#> would not load - not saved", _elementName.c_str() );
            return AssetWriteResult::Failed;
        }
        string newText;
        if ( ProjectSettingsDocumentInternal::spliceElement( fileText, _elementName, elementText, newText ) == false )
        {
            SW_LOG_WARNING_ID( "ProjectSettings.ProjectSettingsCouldNot", "Project settings: <%#> could not be placed in %# - not saved", _elementName.c_str(), _path.c_str() );
            return AssetWriteResult::Failed;
        }
        // 바꾼 글을 다시 읽어 같은 요소인지 본다 — 원문에서 위치를 잘못 잡았으면(속성 값 안의 `>` 등) 파일을 쓰지 않는다.
        const ReflectedInstance reread = ReflectedInstance::create( *_pType );
        if ( reread.isValid() == false )
            return AssetWriteResult::Failed;
        const bool bSame = readInto( reread.get(), newText ) == ReadResult::Read && XMLSerializer::serialize( reread.get(), *_pType ) == XMLSerializer::serialize( _current.get(), *_pType );
        if ( bSame == false )
        {
            SW_LOG_WARNING_ID( "ProjectSettings.ProjectSettingsRewritingDid", "Project settings: rewriting <%#> in %# did not round-trip - not saved", _elementName.c_str(), _path.c_str() );
            return AssetWriteResult::Failed;
        }
        return writer.writeText( _path, newText );
    }

    bool ProjectSettingsDocument::saveDocument( AssetWriter& writer )
    {
        if ( _current.isValid() == false || isLoadFailed() )
            return false;
        // 글을 못 만들면 쓰지 않는다 — 빈 글을 그대로 쓰면 멀쩡한 설정 파일이 비워진다.
        const expected<string> difference = tryMakeDifferenceText();
        if ( difference.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ProjectSettings.ProjectSettingsNotSaved", "Project settings were not saved to %#: %#", _path.c_str(), difference.error().message() );
            return false;
        }
        const string&          text  = *difference;
        const AssetWriteResult saved = isElementMode() ? saveElement( writer, text ) : writer.writeText( _path, text );
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_WARNING_ID( "ProjectSettings.ProjectSettingsCouldNot2", "Project settings could not be saved to %#", _path.c_str() );
            return false;
        }
        _state.markSaved( text );
        _readResult = ReadResult::Read;
        SW_LOG_INFO_ID( "ProjectSettings.ProjectSettingsSavedKey", "Project settings saved: %# key(s) -> %#", countNonDefaultKeys(), _path.c_str() );
        return true;
    }
} // namespace sw::editor
