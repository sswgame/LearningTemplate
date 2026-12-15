#include "pch.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/XML/XMLBinary.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <pugixml.hpp>

namespace sw
{
    namespace
    {
        /// @brief 에셋 XML 저장 포맷입니다. 줄 접기는 pugixml 이 아니라 wrapLongElementLines 가 합니다.
        inline constexpr uint32 kXMLSaveFormat = pugi::format_default | pugi::format_no_declaration;

        inline constexpr string_view kRawTextBegin = "<![CDATA[";
        inline constexpr string_view kRawTextEnd   = "]]>";

        inline constexpr string_view kCommentBegin          = "<!--";
        inline constexpr string_view kCommentEnd            = "-->";
        inline constexpr string_view kEscapedCarriageReturn = "&#13;";
        inline constexpr string_view kNumericReference      = "&#";

        /** @brief 읽기가 글의 양 끝에서 다듬는 글자입니다. `\r` 은 들지 않는다 — 글자 참조(`&#13;`)로만 저장되므로 읽은 글에 있으면 들여쓰기가 아니라 값이다. */
        bool isTrimmedSpace( utf8 character )
        {
            return character == ' ' || character == '\t' || character == '\n';
        }

        bool isTextNode( const pugi::xml_node& node )
        {
            return node.type() == pugi::node_pcdata || node.type() == pugi::node_cdata;
        }

        /**
         * @brief 원소의 글을 씁니다. 양 끝에 공백이 있는 글은 CDATA 로 씁니다.
         * @details 읽기는 글의 양 끝 공백을 다듬는다(보기 좋게 들여 쓴 글을 값으로 읽지 않게). 그래서 값에 든 공백은 다듬지 않는 CDATA 에만 남는다.
         *          CDATA 에 담지 못하는 두 글은 저장이 나눠 담고(`]]>` 는 pugixml 이, `\r` 은 `escapeCarriageReturns` 가) 읽기가 잇는다(`joinElementText`).
         */
        void setElementText( pugi::xml_node node, const utf8* pText )
        {
            const string_view text{ pText };
            const bool        bEdgeSpace = text.empty() == false && ( isTrimmedSpace( text.front() ) || isTrimmedSpace( text.back() ) );
            pugi::xml_node    oldText    = node.first_child();
            while ( oldText.empty() == false && isTextNode( oldText ) == false )
            {
                oldText = oldText.next_sibling();
            }
            const pugi::xml_node_type type    = bEdgeSpace ? pugi::node_cdata : pugi::node_pcdata;
            pugi::xml_node            written = oldText.empty() ? node.append_child( type ) : node.insert_child_before( type, oldText );
            (void)written.set_value( pText ); // 옛 글을 지우기 전에 쓴다 — `pText` 가 옛 글을 가리킬 수 있다(`setValue( getText() )`)
            while ( oldText.empty() == false )
            {
                const pugi::xml_node next = oldText.next_sibling();
                if ( isTextNode( oldText ) )
                    (void)node.remove_child( oldText );
                oldText = next;
            }
        }

        /**
         * @brief 저장이 나눠 담은 글을 원소마다 하나로 되돌립니다. @p bTrim 이면 양 끝 공백도 다듬습니다(pugixml 이 다듬지 않고 읽었을 때).
         * @details 글자 참조를 푼 뒤에 다듬는 pugixml 의 다듬기는 값에 든 `&#13;` 까지 지운다. 줄 끝의 `\r` 은 읽을 때 `\n` 이 되므로 남은 `\r` 은 모두 값이다.
         */
        void joinElementText( const pugi::xml_node& root, bool bTrim )
        {
            vector<pugi::xml_node> listPending{ root };
            while ( listPending.empty() == false )
            {
                pugi::xml_node node = listPending.back();
                listPending.pop_back();
                for ( pugi::xml_node child = node.first_child(); child.empty() == false; child = child.next_sibling() )
                {
                    if ( child.type() == pugi::node_element )
                        listPending.push_back( child );
                    if ( bTrim == false || child.type() != pugi::node_pcdata )
                        continue;
                    string_view trimmed{ child.value() };
                    while ( trimmed.empty() == false && isTrimmedSpace( trimmed.front() ) )
                    {
                        trimmed.remove_prefix( 1 );
                    }
                    while ( trimmed.empty() == false && isTrimmedSpace( trimmed.back() ) )
                    {
                        trimmed.remove_suffix( 1 );
                    }
                    const string text{ trimmed };
                    (void)child.set_value( text.c_str() );
                }
                for ( pugi::xml_node child = node.first_child(); child.empty() == false; child = child.next_sibling() )
                {
                    // 저장이 나눈 조각에는 CDATA 가 있다. 주석이 가른 글(PCDATA 둘)은 잇지 않는다
                    const pugi::xml_node next    = child.next_sibling();
                    const bool           bPieces = isTextNode( child ) && isTextNode( next ) && ( child.type() == pugi::node_cdata || next.type() == pugi::node_cdata );
                    if ( bPieces == false )
                        continue;
                    string joined{ child.value() };
                    for ( pugi::xml_node piece = next; isTextNode( piece ); piece = child.next_sibling() )
                    {
                        joined.append( piece.value() );
                        (void)node.remove_child( piece );
                    }
                    pugi::xml_node written = node.insert_child_before( pugi::node_cdata, child );
                    (void)written.set_value( joined.c_str() );
                    (void)node.remove_child( child );
                    child = written;
                }
            }
        }

        /**
         * @brief 원소 글의 `\r` 을 글자 참조로 바꿉니다. CDATA 안이면 CDATA 를 끊고 참조를 넣습니다.
         * @details XML 읽기는 글의 `\r\n` · `\r` 을 `\n` 으로 바꾸므로 값에 든 `\r` 은 참조로만 남는다. pugixml 은 속성에서만 참조로 쓴다.
         */
        string escapeCarriageReturns( const string& xml )
        {
            if ( xml.find( '\r' ) == string::npos )
                return xml;
            string result;
            result.reserve( xml.size() + xml.size() / 4 );
            bool   bInRawText = false;
            size_t position   = 0;
            while ( position < xml.size() )
            {
                const string_view rest  = string_view{ xml }.substr( position );
                const string_view bound = bInRawText ? kRawTextEnd : kRawTextBegin;
                string_view       token = rest.substr( 0, 1 );
                if ( StringUtil::startsWith( rest, bound ) )
                {
                    token      = bound;
                    bInRawText = bInRawText == false;
                }
                else if ( bInRawText == false && StringUtil::startsWith( rest, kCommentBegin ) )
                {
                    const size_t commentEnd = rest.find( kCommentEnd ); // 주석 속 `<![CDATA[` 는 글이 아니다
                    token                   = commentEnd == string_view::npos ? rest : rest.substr( 0, commentEnd );
                }
                position += token.size();
                if ( token != "\r" )
                {
                    result.append( token );
                    continue;
                }
                if ( bInRawText )
                    result.append( kRawTextEnd );
                result.append( kEscapedCarriageReturn );
                if ( bInRawText )
                    result.append( kRawTextBegin );
            }
            return result;
        }

        /// @brief 이 길이를 넘는 요소 줄만 속성 단위로 접습니다.
        inline constexpr size_t kXMLWrapColumn = 120;

        /**
         * @brief 시작 태그의 끝(따옴표 밖의 첫 `>`) 위치입니다. 없으면 npos 입니다.
         * @details 접는 것은 시작 태그의 속성뿐이다. 그 뒤는 요소 텍스트인데, pugixml 은 텍스트 안의 `"` 를 이스케이프하지 않는다 —
         *          줄 끝까지 따옴표를 세면 `<item>The "Fire" and "Ice" …</item>` 같은 텍스트 속 공백에서 줄을 접게 되고, 읽을 때는
         *          양 끝만 다듬으므로 그 줄바꿈 · 들여쓰기가 값에 영영 남는다(씬 · 직렬화한 문자열 목록 · 맵 값이 모두 이 길로 저장된다).
         */
        size_t findStartTagEnd( string_view line, size_t from )
        {
            bool bInQuotes = false;
            for ( size_t charIndex = from; charIndex < line.size(); ++charIndex )
            {
                if ( line[charIndex] == '"' )
                    bInQuotes = bInQuotes == false;
                else if ( line[charIndex] == '>' && bInQuotes == false )
                    return charIndex;
            }
            return string_view::npos;
        }

        /**
         * @brief 한 줄에 담긴 속성들의 끝 위치를 모읍니다. 부르는 쪽이 줄을 시작 태그까지 잘라 넘깁니다(`findStartTagEnd`).
         * @details 속성 값 안에도 공백이 있으므로 따옴표 밖의 공백만 경계로 셉니다. 값 안의 따옴표는
         *          XML 이 `&quot;` 로 이스케이프하므로 따옴표 쌍만 세면 안전합니다 — 속성 안에서는. 요소 텍스트의 따옴표는
         *          이스케이프되지 않으므로 거기까지 세면 안 됩니다.
         * @param outListEnd 각 속성의 끝 위치(반열림). 첫 원소가 첫 속성의 끝입니다.
         */
        void collectAttributeEnds( string_view line, size_t from, vector<size_t>& outListEnd )
        {
            bool bInQuotes = false;
            for ( size_t charIndex = from; charIndex < line.size(); ++charIndex )
            {
                if ( line[charIndex] != '"' )
                    continue;
                bInQuotes = bInQuotes == false;
                if ( bInQuotes == false )
                    outListEnd.push_back( charIndex + 1 );
            }
        }

        /**
         * @brief 너무 긴 요소 줄을 속성 단위로 접습니다.
         * @details 리플렉션 직렬화는 스칼라를 속성으로 씁니다. 필드가 20개면 속성 20개짜리 요소가
         *          한 줄이 되어 1,000자를 넘고, 읽기도 어렵고 한 글자만 고쳐도 diff 가 줄 전체를
         *          바뀐 것으로 표시합니다.
         *
         *          pugixml 의 `format_indent_attributes` 는 태그 이름만 남기고 속성을 모두 아래로
         *          내려서, 짧은 요소까지 여러 줄로 흩어지고 무슨 요소인지 눈에 덜 들어옵니다.
         *          그래서 직접 접습니다. 짧은 줄은 그대로 두고, 긴 줄만 첫 속성을 태그 옆에
         *          남긴 채 나머지를 한 줄에 하나씩 내립니다.
         *
         *              <RenderGraphPassDesc _name="Shadow"
         *                  _type="Shadow"
         *                  _depthAttachment="ShadowMap" />
         */
        string wrapLongElementLines( string_view xml )
        {
            string result;
            result.reserve( xml.size() + xml.size() / 4 );

            vector<size_t> listAttributeEnd;
            bool           bFirstLine = true;
            bool           bInRawText = false; // CDATA 의 글은 `<` 를 이스케이프하지 않는다 — 글 속 줄을 시작 태그로 보고 접지 않는다
            for ( const string_view line : StringUtil::split( xml, "\n" ) )
            {
                if ( bFirstLine == false )
                    result.push_back( '\n' );
                bFirstLine = false;

                const auto isIndent = []( utf8 character )
                { return character == '\t' || character == ' '; };
                size_t indentLength = 0;
                while ( indentLength < line.size() && isIndent( line[indentLength] ) )
                {
                    ++indentLength;
                }

                // 접을 대상: 충분히 길고, 여는 태그이며, 속성이 둘 이상인 줄.
                const bool bOpenTag = bInRawText == false && ( indentLength + 1 < line.size() ) && line[indentLength] == '<' &&
                                      line[indentLength + 1] != '/' && line[indentLength + 1] != '!' && line[indentLength + 1] != '?';
                size_t boundPosition = line.find( bInRawText ? kRawTextEnd : kRawTextBegin );
                while ( boundPosition != string_view::npos ) // 나눠 담은 글은 한 줄에 CDATA 가 여럿이다
                {
                    boundPosition += bInRawText ? kRawTextEnd.size() : kRawTextBegin.size();
                    bInRawText    = bInRawText == false;
                    boundPosition = line.find( bInRawText ? kRawTextEnd : kRawTextBegin, boundPosition );
                }
                const size_t firstSpace = line.find( ' ', indentLength );
                const size_t tagEnd     = bOpenTag ? findStartTagEnd( line, indentLength ) : string_view::npos;

                // 속성은 시작 태그 안에서만 찾는다(`findStartTagEnd` 설명). 태그 이름 뒤 첫 공백이 태그 밖이면 속성이 없는 요소다.
                listAttributeEnd.clear();
                const bool bWrapAttributes = line.size() > kXMLWrapColumn && bOpenTag && firstSpace != string_view::npos && tagEnd != string_view::npos && firstSpace < tagEnd;
                if ( bWrapAttributes )
                    collectAttributeEnds( line.substr( 0, tagEnd ), firstSpace, listAttributeEnd );

                if ( listAttributeEnd.size() < 2 )
                {
                    result.append( line.data(), line.size() );
                    continue;
                }

                // 태그 + 첫 속성은 같은 줄에 둔다. 무슨 요소인지가 먼저 보여야 한다.
                // 길이를 함께 넘기므로 널 종단이 필요 없다(검사기가 (ptr, count) 오버로드를 모른다).
                // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
                result.append( line.data(), listAttributeEnd[0] );

                // 이어지는 속성은 첫 속성과 같은 열에 세운다. `<TagName ` 만큼의 폭을 들여쓰기
                // 뒤부터 측정해서 공백으로 메우므로, 탭 폭이 몇이든 세로줄이 맞는다.
                const size_t alignColumn = firstSpace + 1 - indentLength;

                for ( size_t attributeIndex = 1; attributeIndex < listAttributeEnd.size(); ++attributeIndex )
                {
                    size_t tokenStart = listAttributeEnd[attributeIndex - 1];
                    while ( tokenStart < line.size() && line[tokenStart] == ' ' )
                    {
                        ++tokenStart;
                    }

                    result.push_back( '\n' );
                    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) — 길이를 함께 넘긴다(위 첫 속성과 같다)
                    result.append( line.data(), indentLength );
                    result.append( alignColumn, ' ' );
                    result.append( line.data() + tokenStart, listAttributeEnd[attributeIndex] - tokenStart );
                }

                // 마지막 속성 뒤의 꼬리( "/>" 또는 ">" )는 그대로 붙인다.
                const size_t tailStart = listAttributeEnd.back();
                if ( tailStart < line.size() )
                    result.append( line.data() + tailStart, line.size() - tailStart );
            }

            return result;
        }

        struct XMLStringWriter : pugi::xml_writer
        {
            string _result;

            void write( const void* pData, size_t size ) override
            {
                _result.append( static_cast<const utf8*>( pData ), size );
            }
        };

        struct XMLDocumentInternal
        {
            /**
             * @brief pugixml 의 전역 할당 함수를 sw 할당자(`Memory::allocate` · `Memory::free`)로 바꿉니다. 처음 부를 때 한 번만 하고 되돌리지 않습니다.
             * @details pugixml 의 할당 함수는 프로세스 전역(pugixml 라이브러리 하나)입니다. 바꾸기 전에 잡은 블록을 바꾼 뒤에 풀면 sw 할당자가 남의 블록을
             *          받으므로, 문서 트리가 하나라도 생기기 전에(`XMLDocument::Impl` 의 첫 멤버) 부릅니다. 엔진에서 pugixml 을 쓰는 곳은 이 파일뿐입니다.
             *          되돌리지 않는 이유도 같습니다 — 종료 중에 풀리는 문서가 CRT `free` 로 sw 블록을 풀게 됩니다.
             */
            static bool installSwAllocator()
            {
                static const bool s_bInstalled = setSwAllocator();
                return s_bInstalled;
            }

            static bool setSwAllocator()
            {
                pugi::set_memory_management_functions( &Memory::allocate, &Memory::free );
                return true;
            }

            /** @brief 쿠킹본 레코드의 핸들은 주소의 가장 낮은 비트를 세운다 — 두 레코드 · pugixml 노드 모두 4 바이트 정렬이라 그 비트는 늘 비어 있다. */
            static constexpr uintptr_t kCookedBit = 1;

            template <typename TRecord>
            static void* makeCooked( const TRecord* pRecord )
            {
                return pRecord != nullptr ? reinterpret_cast<void*>( reinterpret_cast<uintptr_t>( pRecord ) | kCookedBit ) : nullptr;
            }

            /** @brief 쿠킹본 레코드의 핸들이면 그 레코드, 아니면 nullptr 입니다. */
            template <typename TRecord>
            static const TRecord* findCooked( void* pPointer )
            {
                const uintptr_t value = reinterpret_cast<uintptr_t>( pPointer );
                return ( value & kCookedBit ) != 0 ? reinterpret_cast<const TRecord*>( value & ~kCookedBit ) : nullptr;
            }

            /** @brief 글 문서의 노드입니다. 쿠킹본의 핸들이면 빈 노드라 쓰기 함수가 아무것도 하지 않는다. */
            static pugi::xml_node asNode( void* pPointer )
            {
                return findCooked<XMLBinaryNode>( pPointer ) != nullptr ? pugi::xml_node{} : pugi::xml_node{ static_cast<pugi::xml_node_struct*>( pPointer ) };
            }

            static pugi::xml_attribute asAttribute( void* pPointer )
            {
                return findCooked<XMLBinaryAttribute>( pPointer ) != nullptr ? pugi::xml_attribute{} : pugi::xml_attribute{ static_cast<pugi::xml_attribute_struct*>( pPointer ) };
            }

            /** @brief 쿠킹본의 원소 @p pNode 부터 이름 @p pName 인 첫 형제입니다(nullptr 이름이면 그대로). 없으면 nullptr 입니다. */
            static const XMLBinaryNode* findCookedSibling( const XMLBinaryNode* pNode, const utf8* pName )
            {
                if ( pName == nullptr )
                    return pNode;
                while ( pNode != nullptr && XMLNode::isSameName( XMLBinary::getText( *pNode, pNode->_name ), pName ) == false )
                {
                    pNode = XMLBinary::findNode( *pNode, pNode->_nextSibling );
                }
                return pNode;
            }

            /** @brief 쿠킹본의 원소를 글 노드 @p target 으로 옮깁니다(다른 문서에 붙이기 · 글로 쓰기). */
            static void copyCooked( const XMLBinaryNode& source, pugi::xml_node target )
            {
                for ( const XMLBinaryAttribute* pAttribute = XMLBinary::findAttribute( source ); pAttribute != nullptr; pAttribute = XMLBinary::findNextAttribute( *pAttribute ) )
                {
                    target.append_attribute( XMLBinary::getText( *pAttribute, pAttribute->_name ) ).set_value( XMLBinary::getText( *pAttribute, pAttribute->_value ) );
                }
                const utf8* pText = XMLBinary::getText( source, source._text );
                if ( pText[0] != 0 )
                    setElementText( target, pText );
                for ( const XMLBinaryNode* pChild = XMLBinary::findNode( source, source._firstChild ); pChild != nullptr; pChild = XMLBinary::findNode( *pChild, pChild->_nextSibling ) )
                {
                    copyCooked( *pChild, target.append_child( XMLBinary::getText( *pChild, pChild->_name ) ) );
                }
            }

            /**
             * @brief 한 요소에 같은 이름(`hashed_string::isSameNameText`)의 속성이 둘 이상이거나, 대소문자만 다른 자식 원소 이름이 함께 있는 첫 요소를 찾습니다. 없으면 빈 노드입니다.
             * @details XML 1.0 은 중복 속성을 잘 짜이지 않은 글로 보지만 pugixml 은 받고, 이름으로 찾으면 첫 값만 읽혀 손으로 고친 둘째 값이 조용히 버려진다.
             *          이름은 대소문자를 무시해 찾으므로 `<Width>` 와 `<width>` 도 같은 칸을 두고 다툰다. 철자까지 같은 자식 원소는 목록이라 겹쳐도 된다.
             *          속성은 요소마다 몇 개뿐이라 둘씩 비교한다. 재귀 대신 스택으로 돈다(깊은 중첩에서 C 스택을 쓰지 않는다).
             * @param outFirst · outSecond 겹친 두 이름입니다. @param outbAttribute 속성끼리 겹쳤으면 true 입니다.
             */
            static pugi::xml_node findRepeatedName( const pugi::xml_node& root, string& outFirst, string& outSecond, bool& outbAttribute )
            {
                vector<pugi::xml_node> listPending{ root };
                vector<string_view>    listChildName;
                while ( listPending.empty() == false )
                {
                    const pugi::xml_node node = listPending.back();
                    listPending.pop_back();
                    for ( pugi::xml_attribute attribute = node.first_attribute(); attribute; attribute = attribute.next_attribute() )
                    {
                        for ( pugi::xml_attribute later = attribute.next_attribute(); later; later = later.next_attribute() )
                        {
                            if ( hashed_string::isSameNameText( attribute.name(), later.name() ) )
                            {
                                outFirst      = attribute.name();
                                outSecond     = later.name();
                                outbAttribute = true;
                                return node;
                            }
                        }
                    }
                    listChildName.clear();
                    for ( pugi::xml_node child = node.first_child(); child; child = child.next_sibling() )
                    {
                        if ( child.type() != pugi::node_element )
                            continue;
                        listPending.push_back( child );
                        listChildName.push_back( child.name() );
                    }
                    string_view first;
                    string_view second;
                    if ( hashed_string::findCaseVariantPair( listChildName.data(), listChildName.size(), first, second ) )
                    {
                        outFirst      = string( first );
                        outSecond     = string( second );
                        outbAttribute = false;
                        return node;
                    }
                }
                return pugi::xml_node{};
            }

            /** @brief 문서 입구 상한(`ReadLimits::forDocument`)에서 걸린 칸입니다. */
            enum class ExceededLimit : uint8
            {
                None,
                Depth,     ///< 원소 중첩(루트가 1)
                NodeCount, ///< 원소와 속성 수의 합
            };

            /** @brief 원소 중첩과 원소 · 속성 수가 문서 입구 상한 안인지 봅니다. 부모 포인터로 돌아 스택 · 할당이 없다. */
            [[nodiscard]] static ExceededLimit findExceededLimit( const pugi::xml_node& document )
            {
                constexpr ReadLimits kLimits   = ReadLimits::forDocument();
                uint32               depth     = 0;
                uint64               nodeCount = 0;
                pugi::xml_node       node      = document;
                while ( true )
                {
                    if ( node.type() == pugi::node_element )
                    {
                        if ( kLimits.allowsDepth( depth ) == false )
                            return ExceededLimit::Depth;
                        ++nodeCount;
                        for ( pugi::xml_attribute attribute = node.first_attribute(); attribute; attribute = attribute.next_attribute() )
                        {
                            ++nodeCount;
                        }
                        if ( kLimits.allowsCounted( nodeCount ) == false )
                            return ExceededLimit::NodeCount;
                    }
                    if ( const pugi::xml_node child = node.first_child() )
                    {
                        ++depth;
                        node = child;
                        continue;
                    }
                    while ( node != document && node.next_sibling().empty() )
                    {
                        node = node.parent();
                        --depth;
                    }
                    if ( node == document )
                        return ExceededLimit::None;
                    node = node.next_sibling();
                }
            }

            // 이름 찾기는 모두 XMLNode::isSameName 을 지난다. pugixml child · attribute 도 같은 차례 훑기라 더 드는 일은 없다.
            static pugi::xml_node findSibling( pugi::xml_node node, const utf8* pName )
            {
                if ( node.empty() || pName == nullptr )
                    return {};
                for ( pugi::xml_node sibling = node; sibling.empty() == false; sibling = sibling.next_sibling() )
                {
                    if ( XMLNode::isSameName( sibling.name(), pName ) )
                        return sibling;
                }
                return {};
            }

            static pugi::xml_node findChild( pugi::xml_node parent, const utf8* pName )
            {
                if ( parent.empty() || pName == nullptr )
                    return {};
                return findSibling( parent.first_child(), pName );
            }

            static pugi::xml_attribute findAttr( pugi::xml_node node, const utf8* pName )
            {
                if ( node.empty() || pName == nullptr )
                    return {};
                for ( pugi::xml_attribute attribute = node.first_attribute(); attribute; attribute = attribute.next_attribute() )
                {
                    if ( XMLNode::isSameName( attribute.name(), pName ) )
                        return attribute;
                }
                return {};
            }

            /** @brief 값 글 하나를 타입으로 읽습니다. 글이 타입이 아니면 false 입니다(없음은 부르는 쪽이 nullptr 로 먼저 가른다). */
            [[nodiscard]] static bool parseText( const utf8* pText, int32& outValue ) { return StringUtil::parseInt( StringUtil::trim( pText ), outValue ); }
            [[nodiscard]] static bool parseText( const utf8* pText, uint32& outValue )
            {
                uint64     wide{ 0 };
                const bool bParsed = StringUtil::parseUint64( StringUtil::trim( pText ), wide ) && wide <= MathUtil::kMaxUInt32;
                outValue           = static_cast<uint32>( wide );
                return bParsed;
            }
            [[nodiscard]] static bool parseText( const utf8* pText, float32& outValue ) { return StringUtil::parseFloat( StringUtil::trim( pText ), outValue ); }
            [[nodiscard]] static bool parseText( const utf8* pText, bool& outValue ) { return StringUtil::tryParseBool( StringUtil::trim( pText ), outValue ); }
            [[nodiscard]] static bool parseText( const utf8* pText, string& outValue )
            {
                outValue = pText;
                return true;
            }

            static const utf8* getTypeLabel( const int32& ) { return "integer"; }
            static const utf8* getTypeLabel( const uint32& ) { return "unsigned integer"; }
            static const utf8* getTypeLabel( const float32& ) { return "number"; }
            static const utf8* getTypeLabel( const bool& ) { return "boolean"; }
            static const utf8* getTypeLabel( const string& ) { return "text"; }
        };

        /** @brief 속성 · 자식 글 하나를 읽고, 깨졌으면 원소 · 이름 · 글과 함께 오류를 남깁니다. 결과는 0 읽음 · 1 없음 · 2 깨짐입니다. */
        template <typename T>
        uint8 readNodeValueText( const utf8* pElementName, const utf8* pKind, const utf8* pID, const utf8* pName, const utf8* pText, T& outValue, ValidationContext& context )
        {
            if ( pText == nullptr )
                return 1;
            if ( XMLDocumentInternal::parseText( pText, outValue ) )
                return 0;
            context.addError( pID, "<%#> %# '%#' is not a %#: '%#'", pElementName, pKind, pName, XMLDocumentInternal::getTypeLabel( outValue ), pText );
            return 2;
        }
    } // namespace
} // namespace sw

namespace sw
{
    struct XMLDocument::Impl
    {
        bool               _bSwAllocator{ XMLDocumentInternal::installSwAllocator() }; ///< `doc` 보다 먼저 선다(할당 함수를 먼저 바꾼다)
        pugi::xml_document doc;
        vector<uint8>      _listCookedByte{}; ///< 이진 쿠킹본이면 그 바이트(글 나무는 비었다)
        string             _sourceText{};     ///< 파일의 원문(`getSourceText`). 펼친 글 · 쿠킹본이면 비었다
    };

    const utf8* XMLAttribute::getName() const
    {
        if ( const XMLBinaryAttribute* pCooked = XMLDocumentInternal::findCooked<XMLBinaryAttribute>( _pAttr ) )
            return XMLBinary::getText( *pCooked, pCooked->_name );
        const pugi::xml_attribute attr = XMLDocumentInternal::asAttribute( _pAttr );
        return attr.name();
    }

    const utf8* XMLAttribute::getValue() const
    {
        if ( const XMLBinaryAttribute* pCooked = XMLDocumentInternal::findCooked<XMLBinaryAttribute>( _pAttr ) )
            return XMLBinary::getText( *pCooked, pCooked->_value );
        const pugi::xml_attribute attr = XMLDocumentInternal::asAttribute( _pAttr );
        return attr.value();
    }

    XMLAttribute XMLAttribute::getNext() const
    {
        if ( const XMLBinaryAttribute* pCooked = XMLDocumentInternal::findCooked<XMLBinaryAttribute>( _pAttr ) )
            return XMLAttribute{ XMLDocumentInternal::makeCooked( XMLBinary::findNextAttribute( *pCooked ) ) };
        const pugi::xml_attribute attr = XMLDocumentInternal::asAttribute( _pAttr );
        if ( attr.empty() )
            return {};
        return XMLAttribute{ attr.next_attribute().internal_object() };
    }

    const utf8* XMLNode::getName() const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
            return XMLBinary::getText( *pCooked, pCooked->_name );
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        return pNode.name();
    }

    bool XMLAttribute::isNamed( const utf8* pName ) const
    {
        return isValid() && XMLNode::isSameName( getName(), pName );
    }

    bool XMLNode::isNamed( const utf8* pName ) const
    {
        return isValid() && isSameName( getName(), pName );
    }

    bool XMLNode::isSameName( const utf8* pWritten, const utf8* pCanonical )
    {
        return pWritten != nullptr && pCanonical != nullptr && hashed_string::matchesWrittenName( pWritten, pCanonical );
    }

    bool XMLNode::isElement() const
    {
        return isValid() && StringUtil::isNullOrEmpty( getName() ) == false;
    }

    const utf8* XMLNode::getText() const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
            return XMLBinary::getText( *pCooked, pCooked->_text );
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        return pNode.child_value();
    }

    optional<size_t> XMLNode::getSourceOffset() const
    {
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return nullopt;
        const ptrdiff_t offset = pNode.offset_debug(); // pugixml 도 모르면 음수다(파싱하지 않은 노드)
        if ( offset < 0 )
            return nullopt;
        return static_cast<size_t>( offset );
    }

    const utf8* XMLNode::findAttribute( const utf8* pName ) const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
        {
            const XMLBinaryAttribute* pAttribute = pName != nullptr ? XMLBinary::findAttribute( *pCooked ) : nullptr;
            while ( pAttribute != nullptr && isSameName( XMLBinary::getText( *pAttribute, pAttribute->_name ), pName ) == false )
            {
                pAttribute = XMLBinary::findNextAttribute( *pAttribute );
            }
            return pAttribute != nullptr ? XMLBinary::getText( *pAttribute, pAttribute->_value ) : nullptr;
        }
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return nullptr;
        const pugi::xml_attribute pAttr = XMLDocumentInternal::findAttr( pNode, pName );
        if ( pAttr.empty() == false )
            return pAttr.value();
        return nullptr;
    }

    string_view XMLNode::getAttributeText( const utf8* pName ) const
    {
        const utf8* pValue = findAttribute( pName );
        return ( pValue != nullptr ) ? string_view( pValue ) : string_view{};
    }

    template <typename T>
    ReadResult XMLNode::parseAttributeValue( const utf8* pName, T& outValue, ValidationContext& context ) const
    {
        return static_cast<ReadResult>( readNodeValueText( getName(), "attribute", "Xml.AttributeTypeMismatch", pName, findAttribute( pName ), outValue, context ) );
    }

    template <typename T>
    ReadResult XMLNode::parseChildValue( const utf8* pName, T& outValue, ValidationContext& context ) const
    {
        return static_cast<ReadResult>( readNodeValueText( getName(), "child", "Xml.ChildTypeMismatch", pName, findChildText( pName ), outValue, context ) );
    }

    template SW_API ReadResult XMLNode::parseAttributeValue<int32>( const utf8*, int32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseAttributeValue<uint32>( const utf8*, uint32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseAttributeValue<float32>( const utf8*, float32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseAttributeValue<bool>( const utf8*, bool&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseAttributeValue<string>( const utf8*, string&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseChildValue<int32>( const utf8*, int32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseChildValue<uint32>( const utf8*, uint32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseChildValue<float32>( const utf8*, float32&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseChildValue<bool>( const utf8*, bool&, ValidationContext& ) const;
    template SW_API ReadResult XMLNode::parseChildValue<string>( const utf8*, string&, ValidationContext& ) const;

    bool XMLNode::isKnownName( const utf8* pName, const utf8* const* ppKnown, uint32 knownCount )
    {
        for ( uint32 index = 0; index < knownCount; ++index )
        {
            if ( isSameName( pName, ppKnown[index] ) )
                return true;
        }
        return false;
    }

    uint32 XMLNode::collectUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName, AcceptNameFunction pfnAlsoKnown ) const
    {
        uint32 unknownCount{ 0 };
        for ( XMLAttribute attribute = getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            const utf8* pName  = attribute.getName();
            const bool  bKnown = isKnownName( pName, ppKnown, knownCount ) || ( pfnAlsoKnown != nullptr && pfnAlsoKnown( pName ) );
            if ( bKnown )
                continue;
            outListName.push_back( pName );
            ++unknownCount;
        }
        return unknownCount;
    }

    uint32 XMLNode::collectUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName ) const
    {
        uint32 unknownCount{ 0 };
        for ( XMLNode child = findChild(); child; child = child.findNextSibling() )
        {
            if ( isKnownName( child.getName(), ppKnown, knownCount ) )
                continue;
            outListName.push_back( child.getName() );
            ++unknownCount;
        }
        return unknownCount;
    }

    bool XMLNode::reportUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context, AcceptNameFunction pfnAlsoKnown ) const
    {
        vector<const utf8*> listName;
        if ( collectUnknownAttributes( ppKnown, knownCount, listName, pfnAlsoKnown ) == 0 )
            return true;
        for ( const utf8* pName : listName )
        {
            context.addError( "Xml.UnknownAttribute", "<%#> has unknown attribute '%#'", getName(), pName );
        }
        return false;
    }

    bool XMLNode::reportUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context ) const
    {
        vector<const utf8*> listName;
        if ( collectUnknownChildren( ppKnown, knownCount, listName ) == 0 )
            return true;
        for ( const utf8* pName : listName )
        {
            context.addError( "Xml.UnknownElement", "<%#> has unknown element <%#>", getName(), pName );
        }
        return false;
    }

    bool XMLNode::acceptRead( ReadResult read, const utf8* pKind, const utf8* pName, Requirement requirement, ValidationContext& context ) const
    {
        if ( read != ReadResult::Missing )
            return read == ReadResult::Read;
        if ( requirement == Requirement::Optional )
            return true;
        context.addError( "Xml.MissingRequired", "<%#> has no required %# '%#'", getName(), pKind, pName );
        return false;
    }

    void XMLNode::reportOutOfRange( const utf8* pName, float64 value, float64 minValue, float64 maxValue, ValidationContext& context ) const
    {
        context.addError( "Xml.AttributeOutOfRange", "<%# %#=\"%#\"> is outside [%#, %#]", getName(), pName, value, minValue, maxValue );
    }

    XMLNode XMLNode::findChild( const utf8* pName ) const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
            return XMLNode{ XMLDocumentInternal::makeCooked( XMLDocumentInternal::findCookedSibling( XMLBinary::findNode( *pCooked, pCooked->_firstChild ), pName ) ) };
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return {};
        if ( pName == nullptr )
            return XMLNode{ pNode.first_child().internal_object() };
        return XMLNode{ XMLDocumentInternal::findChild( pNode, pName ).internal_object() };
    }

    XMLNode XMLNode::findNextSibling( const utf8* pName ) const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
            return XMLNode{ XMLDocumentInternal::makeCooked( XMLDocumentInternal::findCookedSibling( XMLBinary::findNode( *pCooked, pCooked->_nextSibling ), pName ) ) };
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return {};
        const pugi::xml_node pSibling = pNode.next_sibling();
        if ( pName == nullptr )
            return XMLNode{ pSibling.internal_object() };
        return XMLNode{ XMLDocumentInternal::findSibling( pSibling, pName ).internal_object() };
    }

    const utf8* XMLNode::findChildText( const utf8* pName ) const
    {
        const XMLNode childNode = findChild( pName );
        if ( childNode.isValid() == false )
            return nullptr;
        return childNode.getText();
    }

    bool XMLNode::tryCopyChildText( const utf8* pName, string& destination ) const
    {
        const utf8* pValue = findChildText( pName );
        if ( StringUtil::isNullOrEmpty( pValue ) )
            return false;
        destination = pValue;
        return true;
    }

    XMLAttribute XMLNode::getFirstAttribute() const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
            return XMLAttribute{ XMLDocumentInternal::makeCooked( XMLBinary::findAttribute( *pCooked ) ) };
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return {};
        return XMLAttribute{ pNode.first_attribute().internal_object() };
    }

    XMLNode XMLNode::appendChild( const utf8* pName ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return {};
        pugi::xml_node pChild = pNode.append_child( pName );
        return XMLNode{ pChild.internal_object() };
    }

    void XMLNode::appendAttribute( const utf8* pName, const utf8* pValue ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return;
        pugi::xml_attribute pAttr = pNode.append_attribute( pName );
        pAttr.set_value( pValue != nullptr ? pValue : "" );
    }

    void XMLNode::appendAttribute( const utf8* pName, string_view value ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return;
        pugi::xml_attribute pAttr = pNode.append_attribute( pName );
        if ( value.empty() )
        {
            pAttr.set_value( "" );
        }
        else
        {
            const string valueString( value );
            pAttr.set_value( valueString.c_str() );
        }
    }

    void XMLNode::appendAttribute( const utf8* pName, bool value ) const
    {
        appendAttribute( pName, value ? "1" : "0" );
    }

    void XMLNode::setAttribute( const utf8* pName, const utf8* pValue ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return;
        pugi::xml_attribute pAttr = XMLDocumentInternal::findAttr( pNode, pName );
        if ( pAttr.empty() )
        {
            appendAttribute( pName, pValue );
            return;
        }
        // 쓰기는 코드의 철자로 한다 — 대소문자만 다른 옛 철자를 찾았으면 이름도 고쳐 쓴다(파일이 정본 철자로 돌아온다).
        if ( StringUtil::equals( pAttr.name(), pName ) == false )
            pAttr.set_name( pName );
        pAttr.set_value( pValue != nullptr ? pValue : "" );
    }

    void XMLNode::setAttribute( const utf8* pName, string_view value ) const
    {
        setAttribute( pName, string( value ).c_str() );
    }

    void XMLNode::setAttribute( const utf8* pName, bool value ) const
    {
        setAttribute( pName, value ? "1" : "0" );
    }

    void XMLNode::setName( const utf8* pName ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() || pName == nullptr )
            return;
        pNode.set_name( pName );
    }

    bool XMLNode::renameAttribute( const utf8* pOldName, const utf8* pNewName ) const
    {
        pugi::xml_node pNode    = XMLDocumentInternal::asNode( _pNode );
        const bool     bNoNames = pOldName == nullptr || pNewName == nullptr;
        if ( pNode.empty() || bNoNames )
            return false;
        pugi::xml_attribute pAttr = XMLDocumentInternal::findAttr( pNode, pOldName );
        if ( pAttr.empty() )
            return false;
        return pAttr.set_name( pNewName );
    }

    void XMLNode::setValue( const utf8* pValue ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return;
        setElementText( pNode, pValue != nullptr ? pValue : "" );
    }

    void XMLNode::setValue( string_view value ) const
    {
        pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return;
        const string valueString( value );
        setElementText( pNode, valueString.c_str() );
    }

    void XMLNode::setValue( bool value ) const
    {
        setValue( value ? "1" : "0" );
    }

    string XMLNode::toString() const
    {
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( _pNode ) )
        {
            XMLDocument document;
            XMLDocumentInternal::copyCooked( *pCooked, XMLDocumentInternal::asNode( document.appendRoot( getName() )._pNode ) );
            return document.getRoot().toString();
        }
        const pugi::xml_node pNode = XMLDocumentInternal::asNode( _pNode );
        if ( pNode.empty() )
            return {};
        XMLStringWriter writer;
        pNode.print( writer, "\t", kXMLSaveFormat );
        return wrapLongElementLines( escapeCarriageReturns( writer._result ) );
    }

    XMLNode XMLNode::appendClone( XMLNode sourceNode ) const
    {
        pugi::xml_node pNode   = XMLDocumentInternal::asNode( _pNode );
        pugi::xml_node pSource = XMLDocumentInternal::asNode( sourceNode._pNode );
        if ( const XMLBinaryNode* pCooked = XMLDocumentInternal::findCooked<XMLBinaryNode>( sourceNode._pNode ) )
        {
            if ( pNode.empty() )
                return {};
            pugi::xml_node copied = pNode.append_child( sourceNode.getName() );
            XMLDocumentInternal::copyCooked( *pCooked, copied );
            return XMLNode{ copied.internal_object() };
        }
        if ( pNode.empty() || pSource.empty() )
            return {};
        pugi::xml_node cloned = pNode.append_copy( pSource );
        return XMLNode{ cloned.internal_object() };
    }

    bool XMLNode::removeChild( XMLNode child ) const
    {
        pugi::xml_node pNode    = XMLDocumentInternal::asNode( _pNode );
        pugi::xml_node pChild   = XMLDocumentInternal::asNode( child._pNode );
        const bool     bNoNodes = pNode.empty() || pChild.empty();
        if ( bNoNodes || pChild.parent() != pNode )
            return false;
        return pNode.remove_child( pChild );
    }

    bool XMLDocument::isDocumentPath( string_view path )
    {
        return StringUtil::endsWith( path, kFileSuffix, TextCase::IgnoreCase );
    }

    XMLDocument::XMLDocument()
        : _impl{ make_unique<Impl>() }
    {
    }

    XMLDocument::~XMLDocument() = default;

    XMLDocument::XMLDocument( XMLDocument&& other ) noexcept
        : _impl{ std::move( other._impl ) }
        , _lastError{ std::move( other._lastError ) }
    {
    }

    XMLDocument& XMLDocument::operator=( XMLDocument&& other ) noexcept
    {
        if ( this != &other )
        {
            _impl      = std::move( other._impl );
            _lastError = std::move( other._lastError );
        }
        return *this;
    }

    void XMLDocument::clear()
    {
        if ( _impl == nullptr )
            _impl = make_unique<Impl>();
        else
            _impl->doc.reset();
        _impl->_listCookedByte.clear();
    }

    bool XMLDocument::isCooked() const
    {
        return _impl != nullptr && _impl->_listCookedByte.empty() == false;
    }

    bool XMLDocument::attachCooked( Impl& outStaged, string_view bytes, string_view sourceName )
    {
        // 바이트를 복사해 든다 — 부른 쪽의 글은 곧 사라지고, 글 버퍼의 시작은 레코드 정렬을 약속하지 않는다.
        const uint8* pBytes = reinterpret_cast<const uint8*>( bytes.data() );
        outStaged._listCookedByte.assign( pBytes, pBytes + bytes.size() );
        if ( XMLBinary::validate( string_view( reinterpret_cast<const utf8*>( outStaged._listCookedByte.data() ), outStaged._listCookedByte.size() ) ) )
            return true;
        StringBuilder<constant::buffer::kMax256> error;
        error.appendFormat( "%#: the cooked document is broken or of another version - cook the pack again", sourceName );
        _lastError = LastError{ string( error.view() ) };
        SW_LOG_ERROR_ID( "Xml.CookedBroken", "%#", _lastError._message );
        return false;
    }

    bool XMLDocument::parse( string_view xmlText, string_view sourceName )
    {
        return parseText( xmlText, sourceName, false );
    }

    bool XMLDocument::parseKeepingComments( string_view xmlText, string_view sourceName )
    {
        return parseText( xmlText, sourceName, true );
    }

    bool XMLDocument::parseText( string_view xmlText, string_view sourceName, bool bKeepComments )
    {
        _lastError               = LastError{};
        const string_view source = sourceName.empty() ? string_view{ "<memory>" } : sourceName;
        if ( xmlText.empty() )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: empty document", source );
            _lastError = LastError{ string( error.view() ) };
            return false;
        }
        // 새 문서에 읽고 다 읽었을 때만 바꿔 든다. 실패한 다시 읽기는 쓰던 문서와 그 노드 핸들을 그대로 둔다(언리얼 재가져오기가 실패하면 옛 에셋을 두는 꼴).
        unique_ptr<Impl> staged = make_unique<Impl>();
        if ( XMLBinary::isBinary( xmlText ) )
        {
            if ( attachCooked( *staged, xmlText, source ) == false )
                return false;
            _impl = std::move( staged );
            return true;
        }
        // 쿠킹본은 레코드라 글보다 커서 위에서 `XMLBinary::validate` 가 제 상한으로 본다.
        if ( ReadLimits::forDocument().allowsByteCount( xmlText.size() ) == false )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: 문서가 %# 바이트로 상한 %# 바이트를 넘는다", source, xmlText.size(), ReadLimits::kMaxDocumentByteCount );
            _lastError = LastError{ string( error.view() ) };
            SW_LOG_ERROR_ID( "Xml.TooLarge", "%#", _lastError._message );
            return false;
        }

        pugi::xml_document&          doc               = staged->doc;
        const bool                   bNumericReference = xmlText.find( kNumericReference ) != string_view::npos; // 참조로 저장한 `\r` 이 있을 수 있다 — 다듬기를 직접 한다
        const pugi::xml_parse_result result            = doc.load_buffer(
            xmlText.data(),
            xmlText.size(),
            pugi::parse_default | ( bNumericReference ? 0u : pugi::parse_trim_pcdata ) | ( bKeepComments ? pugi::parse_comments : 0u ) );

        if ( result.status != pugi::status_ok )
        {
            // `경로:줄:열: 이유` — IDE 터미널에서 눌러 그 자리로 간다.
            uint32 line   = 0;
            uint32 column = 0;
            StringUtil::getLineAndColumn( xmlText, result.offset > 0 ? static_cast<size_t>( result.offset ) : 0, line, column );
            StringBuilder<constant::buffer::kMax1024> message;
            message.appendFormat( "%#:%#:%#: %#", source, line, column, result.description() );
            _lastError = LastError{ message.c_str() };
            SW_LOG_ERROR_ID( "Xml.ParseError", "XML parse error at %#", _lastError._message );
            return false;
        }

        if ( doc.first_child().empty() )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: no element", source );
            _lastError = LastError{ string( error.view() ) };
            return false;
        }

        const XMLDocumentInternal::ExceededLimit exceeded = XMLDocumentInternal::findExceededLimit( doc );
        if ( exceeded == XMLDocumentInternal::ExceededLimit::Depth )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: elements nest deeper than %#", source, ReadLimits::kMaxDocumentDepth );
            _lastError = LastError{ string( error.view() ) };
            SW_LOG_ERROR_ID( "Xml.TooDeep", "%#", _lastError._message );
            return false;
        }
        if ( exceeded == XMLDocumentInternal::ExceededLimit::NodeCount )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: 원소와 속성이 상한 %# 개를 넘는다", source, ReadLimits::kMaxDocumentNodeCount );
            _lastError = LastError{ string( error.view() ) };
            SW_LOG_ERROR_ID( "Xml.TooLarge", "%#", _lastError._message );
            return false;
        }

        string               firstName;
        string               secondName;
        bool                 bAttribute{ false };
        const pugi::xml_node duplicateNode = XMLDocumentInternal::findRepeatedName( doc, firstName, secondName, bAttribute );
        if ( duplicateNode )
        {
            uint32 line   = 0;
            uint32 column = 0;
            StringUtil::getLineAndColumn( xmlText, static_cast<size_t>( duplicateNode.offset_debug() > 0 ? duplicateNode.offset_debug() : 0 ), line, column );
            StringBuilder<constant::buffer::kMax1024> message;
            if ( bAttribute && firstName == secondName )
            {
                message.appendFormat( "%#:%#:%#: <%#> repeats the attribute '%#'", source, line, column, duplicateNode.name(), firstName );
            }
            else
            {
                message.appendFormat( "%#:%#:%#: <%#> has %# '%#' and '%#' that differ only in case (names ignore case, so both name one field)", source, line, column,
                                      duplicateNode.name(), bAttribute ? "attributes" : "child elements", firstName, secondName );
            }
            _lastError = LastError{ message.c_str() };
            SW_LOG_ERROR_ID( "Xml.ParseError", "XML parse error at %#", _lastError._message );
            return false;
        }
        if ( bNumericReference || xmlText.find( kRawTextBegin ) != string_view::npos )
            joinElementText( doc, bNumericReference );
        // pugixml 은 제 버퍼를 제자리에서 고쳐 쓴다(속성의 줄바꿈 → 공백, 끝 글자 → 널). 줄은 원문으로 세야 해서 따로 든다.
        staged->_sourceText = string( xmlText );
        _impl               = std::move( staged );
        return true;
    }

    bool XMLDocument::loadFromFile( const DiskPath& absPath )
    {
        // 경로로 읽은 파일도 쿠킹 작업의 입력이다 — `FileUtil` 로 바로 읽으면 기록에서 빠진다(`AssetIO::readTextFile`).
        string text;
        if ( AssetIO::readTextFile( absPath, text ) == false )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: cannot read the file (or it was read during cooking outside a cook job)", absPath.str() );
            _lastError = LastError{ string( error.view() ) };
            return false;
        }
        return parse( text, absPath.str() );
    }

    bool XMLDocument::loadDataFile( const AbsolutePath& absPath )
    {
        return loadDataFileAs( absPath, AssetComposeContext::forDocument(), nullptr );
    }

    bool XMLDocument::loadDataFileAs( const AbsolutePath& absPath, const AssetComposeContext& context, string* pOutBaseID )
    {
        string text;
        if ( AssetIO::readTextFile( absPath, text ) == false )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: cannot read the file (or it was read during cooking outside a cook job)", absPath.str() );
            _lastError = LastError{ string( error.view() ) };
            return false;
        }
        if ( pOutBaseID != nullptr )
            *pOutBaseID = DataInheritance::findBasePath( text );
        return parseComposed( text, absPath.str(), context );
    }

    bool XMLDocument::loadAsset( const AssetID& assetID, AssetReadOrigin* pOutOrigin )
    {
        return loadAssetAs( assetID, AssetComposeContext::forDocument(), pOutOrigin, nullptr );
    }

    bool XMLDocument::loadAssetAs( const AssetID& assetID, const AssetComposeContext& context, AssetReadOrigin* pOutOrigin, string* pOutBaseID )
    {
        const string_view relativePath = assetID.view();
        if ( relativePath.empty() )
        {
            _lastError = LastError{ "empty path" };
            return false;
        }
        string          text;
        AssetReadOrigin origin;
        if ( AssetIO::readTextAsset( assetID, text, &origin ) == false )
        {
            // 읽기는 bool 하나라 없는 것과 못 읽은 것을 가르지 못한다. 진 경우에만 같은 찾기 규칙(`hasAsset`)으로 다시 묻는다.
            const bool                               bNotFound = AssetIO::hasAsset( assetID ) == false;
            StringBuilder<constant::buffer::kMax256> error;
            if ( bNotFound )
                error.appendFormat( "%#: not found (no file at that path and no resource by that name)", relativePath );
            else
                error.appendFormat( "%#: cannot read (the asset exists but its bytes could not be read)", relativePath );
            _lastError = LastError{ string( error.view() ), bNotFound };
            return false;
        }
        if ( pOutOrigin != nullptr )
            *pOutOrigin = origin;
        if ( pOutBaseID != nullptr )
            *pOutBaseID = DataInheritance::findBasePath( text );
        // 에셋 id 로 읽었으니 덮어쓰기 층과 다시 읽기 기록이 이 id 를 쓴다(`AssetComposeContext::withAsset`).
        return parseComposed( text, origin.toString(), context.withAsset( assetID ) );
    }

    bool XMLDocument::parseAssetText( string_view xmlText, const AssetID& assetID )
    {
        return parseComposed( xmlText, assetID.view(), AssetComposeContext::forDocument().withAsset( assetID ) );
    }

    bool XMLDocument::parseData( string_view xmlText, string_view sourceName )
    {
        return parseComposed( xmlText, sourceName, AssetComposeContext::forDocument() );
    }

    bool XMLDocument::parseComposed( string_view xmlText, string_view sourceName, const AssetComposeContext& context )
    {
        xmlText = StringUtil::skipUTF8Bom( xmlText ); // 글 입구 모두가 지난다 — 부르는 쪽마다 BOM 을 떼지 않는다
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::compose( xmlText, sourceName, context, flatText, bComposed ) == false )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: its catalog inheritance could not be flattened (the log says why)", sourceName );
            _lastError = LastError{ string( error.view() ) };
            return false;
        }
        if ( parse( bComposed ? string_view( flatText ) : xmlText, sourceName ) == false )
            return false;
        if ( bComposed )
            _impl->_sourceText = string(); // 펼친 글의 줄은 파일의 줄이 아니다
        return true;
    }

    string_view XMLDocument::getSourceText() const
    {
        return _impl != nullptr ? string_view( _impl->_sourceText ) : string_view{};
    }

    uint32 XMLDocument::computeLineNumber( string_view text, const optional<size_t>& offset )
    {
        if ( offset.has_value() == false )
            return 0;
        const size_t end  = MathUtil::min( *offset, text.size() );
        uint32       line = 1;
        for ( size_t index = 0; index < end; ++index )
        {
            if ( text[index] == '\n' )
                ++line;
        }
        return line;
    }

    string XMLDocument::makeSourceError( string_view path, uint32 line, string_view message )
    {
        string error( path );
        if ( line > 0 )
        {
            StringBuilder<constant::buffer::kMax256> errorPart;
            errorPart.appendFormat( ":%#", line );
            error += errorPart.c_str();
        }
        error += ": ";
        error += message;
        return error;
    }

    void XMLSourceText::addError( ValidationContext& context, const utf8* pLogID, const XMLNode& node, string_view message ) const
    {
        if ( _path.empty() )
            context.addErrorAtLine( pLogID, findLine( node ), message );
        else
            context.addError( pLogID, "%#", XMLDocument::makeSourceError( _path, findLine( node ), message ) );
    }

    void XMLSourceText::addIssues( ValidationContext& context, const XMLNode& node, const ValidationContext& issues ) const
    {
        for ( const ValidationIssue& issue : issues.getIssues() )
        {
            addError( context, issue._pLogID, node, issue._message );
        }
    }

    XMLNode XMLDocument::getRoot( const utf8* pName ) const
    {
        if ( _impl == nullptr )
            return {};
        if ( isCooked() )
        {
            const XMLBinaryNode* const pRoot  = XMLBinary::getRoot( _impl->_listCookedByte.data() );
            const bool                 bNamed = pName == nullptr || XMLNode::isSameName( XMLBinary::getText( *pRoot, pRoot->_name ), pName );
            return bNamed ? XMLNode{ XMLDocumentInternal::makeCooked( pRoot ) } : XMLNode{};
        }
        if ( pName == nullptr )
        {
            // 첫 엘리먼트다 — 주석을 남긴 문서(`parseKeepingComments`)는 루트 앞에 주석 노드가 온다.
            pugi::xml_node node = _impl->doc.first_child();
            while ( node && node.type() != pugi::node_element )
            {
                node = node.next_sibling();
            }
            return XMLNode{ node.internal_object() };
        }
        return XMLNode{ XMLDocumentInternal::findChild( _impl->doc, pName ).internal_object() };
    }

    XMLNode XMLDocument::appendRoot( const utf8* pName )
    {
        if ( _impl == nullptr )
            _impl = make_unique<Impl>();
        pugi::xml_node pRoot = _impl->doc.append_child( pName );
        return XMLNode{ pRoot.internal_object() };
    }

    string XMLDocument::saveToString() const
    {
        if ( _impl == nullptr )
            return "";
        if ( isCooked() )
            return getRoot().toString();
        XMLStringWriter writer;
        _impl->doc.save( writer, "\t", kXMLSaveFormat );
        return wrapLongElementLines( escapeCarriageReturns( writer._result ) );
    }

    bool XMLDocument::saveCompleteToFile( const AbsolutePath& absPath ) const
    {
        if ( absPath.empty() )
            return false;
        // 루트가 없는 문서는 빈 글이 된다 - 그대로 쓰면 있던 파일이 비워진다.
        const string text = saveToString();
        if ( text.empty() )
        {
            SW_LOG_ERROR_ID( "Xml.EmptyDocument", "XML document is empty - %# was not written", absPath.c_str() );
            return false;
        }
        return AssetComposer::saveText( absPath, AssetSaveText::makeComplete( text ) );
    }

    string XMLDocument::unescapeString( string_view text )
    {
        StringBuilder<constant::buffer::kMax1024> out;
        for ( size_t index = 0; index < text.size(); ++index )
        {
            if ( text[index] == '&' )
            {
                const string_view remaining = text.substr( index );
                if ( StringUtil::startsWith( remaining, "&amp;" ) )
                {
                    out.append( '&' );
                    index += 4;
                }
                else if ( StringUtil::startsWith( remaining, "&lt;" ) )
                {
                    out.append( '<' );
                    index += 3;
                }
                else if ( StringUtil::startsWith( remaining, "&gt;" ) )
                {
                    out.append( '>' );
                    index += 3;
                }
                else if ( StringUtil::startsWith( remaining, "&quot;" ) )
                {
                    out.append( '"' );
                    index += 5;
                }
                else if ( StringUtil::startsWith( remaining, "&apos;" ) )
                {
                    out.append( '\'' );
                    index += 5;
                }
                else if ( StringUtil::startsWith( remaining, "&#" ) && remaining.find( ';' ) != string_view::npos )
                {
                    // 문자 참조(`&#9;` · `&#x1F600;`) — 쓰는 쪽(`XMLWriter::appendEscaped`)이 속성 값의 탭 · 줄바꿈을 이렇게 쓴다.
                    const size_t      end       = remaining.find( ';' );
                    const bool        bHex      = remaining.size() > 2 && ( remaining[2] == 'x' || remaining[2] == 'X' );
                    const string_view digits    = remaining.substr( bHex ? 3 : 2, end - ( bHex ? 3 : 2 ) );
                    uint64            codepoint = 0;
                    const bool        bParsed   = digits.empty() == false && StringUtil::parseUint64( digits, codepoint, bHex ? 16 : 10 );
                    if ( bParsed && codepoint <= 0x10FFFF )
                    {
                        string encoded;
                        StringUtil::appendUTF8( encoded, static_cast<uint32>( codepoint ) );
                        out.append( encoded.c_str() );
                        index += end;
                    }
                    else
                    {
                        out.append( text[index] );
                    }
                }
                else
                {
                    out.append( text[index] );
                }
            }
            else
            {
                out.append( text[index] );
            }
        }
        return string{ out.view() };
    }
} // namespace sw
