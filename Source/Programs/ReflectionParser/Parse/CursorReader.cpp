#include "pch.h"

#include "Programs/ReflectionParser/Parse/CursorReader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct CursorReaderInternal
        {
            using SourceToken = SourceTokenReader::SourceToken;

            /** @brief 매크로를 쓴 자리로 옮긴 위치입니다. 매크로 정의 안(명령줄 `-D` 버퍼)의 위치로는 소스 토큰을 읽을 수 없습니다. */
            struct ExpansionPoint
            {
                CXFile _file{ nullptr };
                uint32 _offset{ 0 };
            };

            static ExpansionPoint getExpansionPoint( const CXSourceLocation location )
            {
                ExpansionPoint point;
                clang_getExpansionLocation( location, &point._file, nullptr, nullptr, &point._offset );
                return point;
            }

            /** @brief 여는 괄호류면 +1, 닫는 괄호류면 -1 입니다. `<` · `>` 도 셉니다(템플릿 인자 안의 쉼표를 가르지 않게). */
            static int32 getBracketDelta( const string_view spelling ) noexcept
            {
                const bool bOpeningBracket = spelling == "(" || spelling == "[" || spelling == "{" || spelling == "<";
                const bool bClosingBracket = spelling == ")" || spelling == "]" || spelling == "}" || spelling == ">";
                if ( bOpeningBracket || bClosingBracket )
                    return bOpeningBracket ? 1 : -1;
                if ( spelling == ">>" )
                    return -2;
                return 0;
            }

            /** @brief 토큰을 C++ 식 글로 잇습니다. 이름 · 숫자끼리만 띄웁니다(`Mode::Fast` · `-1` · `sw::string("a b")`). */
            static string joinTokens( const vector<SourceToken>& listToken, const size_t begin, const size_t end )
            {
                string text;
                for ( size_t tokenIndex = begin; tokenIndex < end; ++tokenIndex )
                {
                    const SourceToken& token     = listToken[tokenIndex];
                    const bool         bWordLike = token._type == CXToken_Identifier || token._type == CXToken_Keyword || token._type == CXToken_Literal;
                    if ( bWordLike && tokenIndex > begin )
                    {
                        const CXTokenKind previousType = listToken[tokenIndex - 1]._type;
                        const bool        bNeedsSpace  = previousType == CXToken_Identifier || previousType == CXToken_Keyword || previousType == CXToken_Literal;
                        if ( bNeedsSpace )
                            text.push_back( ' ' );
                    }
                    text += token._spelling;
                }
                return text;
            }

            /** @brief 괄호 밖(깊이 0)에서 처음 나오는 식별자 @p name 의 자리입니다. 없으면 @p listToken 의 크기입니다. */
            static size_t findTopLevelName( const vector<SourceToken>& listToken, const string& name )
            {
                int32 depth = 0;
                for ( size_t tokenIndex = 0; tokenIndex < listToken.size(); ++tokenIndex )
                {
                    const SourceToken& token  = listToken[tokenIndex];
                    const bool         bNamed = token._type == CXToken_Identifier && token._spelling == name;
                    if ( depth == 0 && bNamed )
                        return tokenIndex;
                    depth += getBracketDelta( token._spelling );
                }
                return listToken.size();
            }

            /** @brief 타입 이름을 이루는 낱말(이름 · `int` 같은 키워드)인지 봅니다. 한정자(`const` · `struct` …)는 아닙니다. */
            static bool isTypeWord( const SourceToken& token ) noexcept
            {
                if ( token._type == CXToken_Identifier )
                    return true;
                if ( token._type != CXToken_Keyword )
                    return false;
                const string_view spelling = token._spelling;
                return spelling != "const" && spelling != "volatile" && spelling != "struct" && spelling != "class" && spelling != "enum" &&
                       spelling != "typename";
            }

            /**
             * @brief 인자 선언 토큰 한 덩이(`const DamageEvent& damage`)에서 이름을 꺼냅니다. 이름 없이 적었으면 빈 문자열입니다.
             * @details 마지막 토큰이 이름이고 그 앞에 타입이 남아야 이름이다 — `int32` · `sw::TagID` · `const Foo` 는 이름이 없다.
             */
            static string findParameterName( const vector<SourceToken>& listToken, const size_t begin, const size_t end )
            {
                if ( end <= begin + 1 )
                    return {};
                const SourceToken& last = listToken[end - 1];
                if ( last._type != CXToken_Identifier || listToken[end - 2]._spelling == "::" )
                    return {};
                for ( size_t tokenIndex = begin; tokenIndex + 1 < end; ++tokenIndex )
                {
                    if ( isTypeWord( listToken[tokenIndex] ) )
                        return last._spelling;
                }
                return {};
            }

            /** @brief `joinSemanticScopes` 가 어디까지 올라가고 무엇을 건너뛰는지입니다. */
            enum class ScopeJoin : uint8
            {
                All,                 ///< 번역 단위까지 모두 잇는다(정규 이름)
                SkipInlineNamespace, ///< 인라인 이름공간(`std::__1`)은 건너뛴다(형식 정체)
                EnclosingTypes,      ///< 첫 이름공간에서 멈춰 바깥 형식 이름만 붙인다(`Outer::Inner`)
            };

            /** @brief @p cursor 에서 의미 부모를 따라 올라가며 이름을 바깥부터 `::` 로 잇습니다. 이름 없는 범위는 건너뜁니다. */
            static string joinSemanticScopes( const CXCursor cursor, const ScopeJoin join )
            {
                vector<string> listPart;
                for ( CXCursor current = cursor; clang_Cursor_isNull( current ) == 0 && clang_getCursorKind( current ) != CXCursor_TranslationUnit;
                      current          = clang_getCursorSemanticParent( current ) )
                {
                    const bool bNamespace = clang_getCursorKind( current ) == CXCursor_Namespace;
                    if ( join == ScopeJoin::EnclosingTypes && bNamespace )
                        break;
                    const bool bSkip    = join == ScopeJoin::SkipInlineNamespace && bNamespace && clang_Cursor_isInlineNamespace( current ) != 0;
                    string     spelling = CursorReader::getCursorSpelling( current );
                    if ( bSkip == false && spelling.empty() == false )
                        listPart.push_back( std::move( spelling ) );
                }
                StringBuilder<constant::buffer::kMax512> joined;
                for ( auto it = listPart.rbegin(); it != listPart.rend(); ++it )
                {
                    if ( joined.size() > 0 )
                        joined.append( "::" );
                    joined.append( *it );
                }
                return joined.toString();
            }

            struct EnumeratorCollector
            {
                vector<ParsedEnumeratorInfo>* _pListEnumerator;
                vector<CXCursor>              _listCursor; ///< 열거자와 같은 순서의 커서(ENUMERATOR 애노테이션을 읽는다)
            };

            /** @brief enumerator 이름·값과 커서를 수집합니다. */
            static CXChildVisitResult enumeratorCollectorVisitor( CXCursor cursor, CXCursor parent, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_EnumConstantDecl )
                    return CXChildVisit_Continue;

                ParsedEnumeratorInfo enumerator;
                enumerator._name = CursorReader::getCursorSpelling( cursor );
                clang_getExpansionLocation( clang_getCursorLocation( cursor ), nullptr, &enumerator._line, nullptr, nullptr );
                // 밑바탕이 부호 없는 enum 은 부호 없는 값으로 읽는다 — `clang_getEnumConstantDeclValue` 는 늘 부호 있게 넓혀 `uint8` 의 200 이
                // -56 이 된다(생성 코드는 컴파일러 식으로 내므로 맞지만, `--dump` 와 파서 안의 판단이 이 값을 본다).
                const CXType integerType        = clang_getCanonicalType( clang_getEnumDeclIntegerType( parent ) );
                const bool   bUnsigned          = integerType.kind == CXType_Bool || integerType.kind == CXType_Char_U || integerType.kind == CXType_UChar ||
                                                  integerType.kind == CXType_UShort || integerType.kind == CXType_UInt || integerType.kind == CXType_ULong ||
                                                  integerType.kind == CXType_ULongLong;
                enumerator._value               = bUnsigned ? static_cast<int64>( clang_getEnumConstantDeclUnsignedValue( cursor ) ) : clang_getEnumConstantDeclValue( cursor );
                EnumeratorCollector* pCollector = static_cast<EnumeratorCollector*>( data );
                pCollector->_pListEnumerator->push_back( std::move( enumerator ) );
                pCollector->_listCursor.push_back( cursor );
                return CXChildVisit_Continue;
            }

            // 애노테이션 자리 — 자식 속성 · 형식 앞 표식 선언 · 본문 표식
            struct AttributeSearch
            {
                string_view _prefix;
                string      _spelling;
            };

            /** @brief 어휘 부모의 자식을 차례로 보며 @p _target 바로 앞 형제를 찾습니다. */
            struct SiblingSearch
            {
                CXCursor               _target;
                CXCursor               _previous;
                CXCursor               _found;
                uint8                  _bHasPrevious : 1;
                uint8                  _bFound       : 1;
                [[maybe_unused]] uint8 _reserved     : 6;
            };

            static CXChildVisitResult attributeSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                const CXCursorKind cursorKind = clang_getCursorKind( cursor );
                if ( cursorKind != CXCursor_AnnotateAttr && cursorKind != CXCursor_UnexposedAttr )
                    return CXChildVisit_Continue;

                AttributeSearch* pSearch  = static_cast<AttributeSearch*>( data );
                string           spelling = CursorReader::getCursorSpelling( cursor );
                if ( StringUtil::startsWith( spelling, pSearch->_prefix ) == false )
                    return CXChildVisit_Continue;
                pSearch->_spelling = std::move( spelling );
                return CXChildVisit_Break;
            }

            static CXChildVisitResult stringLiteralVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_StringLiteral )
                    return CXChildVisit_Continue;
                *static_cast<string*>( data ) = CursorReader::getCursorSpelling( cursor );
                return CXChildVisit_Break;
            }

            /** @brief libclang 이 다시 쓴 문자열 리터럴 철자(`"…"`, C 이스케이프 · 팔진 `\ooo`)를 원본 바이트로 풉니다. 모양이 다르면 빈 문자열입니다. */
            static string unescapeLiteralSpelling( const string_view spelling )
            {
                // clang `StringLiteral::outputString` 의 거꾸로다: 앞뒤 따옴표, `\\` `\"` `\a\b\f\n\r\t\v`, 인쇄할 수 없는 바이트는 `\ooo`(팔진 셋).
                const bool bQuoted = spelling.size() >= 2 && spelling.front() == '"' && spelling.back() == '"';
                if ( bQuoted == false )
                    return {};
                const string_view body = spelling.substr( 1, spelling.size() - 2 );
                string            result;
                result.reserve( body.size() );
                for ( size_t index = 0; index < body.size(); ++index )
                {
                    const utf8 character = body[index];
                    if ( character != '\\' )
                    {
                        result.push_back( character );
                        continue;
                    }
                    if ( ++index >= body.size() )
                    {
                        result.clear();
                        return result;
                    }
                    const utf8 escaped = body[index];
                    switch ( escaped )
                    {
                        case 'a':
                        {
                            result.push_back( '\a' );
                            break;
                        }
                        case 'b':
                        {
                            result.push_back( '\b' );
                            break;
                        }
                        case 'f':
                        {
                            result.push_back( '\f' );
                            break;
                        }
                        case 'n':
                        {
                            result.push_back( '\n' );
                            break;
                        }
                        case 'r':
                        {
                            result.push_back( '\r' );
                            break;
                        }
                        case 't':
                        {
                            result.push_back( '\t' );
                            break;
                        }
                        case 'v':
                        {
                            result.push_back( '\v' );
                            break;
                        }
                        default:
                        {
                            const bool bOctal = '0' <= escaped && escaped <= '7';
                            if ( bOctal == false )
                            {
                                result.push_back( escaped ); // `\\` · `\"` · `\'`
                                break;
                            }
                            uint32 value  = 0;
                            size_t digits = 0;
                            while ( digits < 3 && index < body.size() )
                            {
                                const bool bOctalDigit = '0' <= body[index] && body[index] <= '7';
                                if ( bOctalDigit == false )
                                    break;
                                value = value * 8 + static_cast<uint32>( body[index] - '0' );
                                ++index;
                                ++digits;
                            }
                            --index;
                            result.push_back( static_cast<utf8>( value & 0xFFu ) );
                            break;
                        }
                    }
                }
                return result;
            }

            static CXChildVisitResult siblingSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                SiblingSearch* pSearch = static_cast<SiblingSearch*>( data );
                if ( clang_equalCursors( cursor, pSearch->_target ) != 0 )
                {
                    pSearch->_bFound = SW_TRUE;
                    if ( pSearch->_bHasPrevious == SW_TRUE )
                        pSearch->_found = pSearch->_previous;
                    return CXChildVisit_Break;
                }
                pSearch->_previous     = cursor;
                pSearch->_bHasPrevious = SW_TRUE;
                return CXChildVisit_Continue;
            }

            /** @brief 식 자식의 수와 마지막 식 자식입니다(기본 인자 식 · 암시 변환 벗기기). */
            struct ExpressionChildren
            {
                CXCursor _last;
                uint32   _count;
            };

            static CXChildVisitResult expressionChildVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_isExpression( clang_getCursorKind( cursor ) ) == 0 )
                    return CXChildVisit_Continue;
                ExpressionChildren& children = *static_cast<ExpressionChildren*>( data );
                children._last               = cursor;
                ++children._count;
                return CXChildVisit_Continue;
            }

            static ExpressionChildren findExpressionChildren( const CXCursor cursor )
            {
                ExpressionChildren children{ clang_getNullCursor(), 0 };
                clang_visitChildren( cursor, expressionChildVisitor, &children );
                return children;
            }

            /** @brief 인자 선언의 토큰 @p listToken 에서 괄호 밖 첫 `=` 뒤의 토큰입니다(기본 인자 식). 없으면 비어 있습니다. */
            static vector<SourceToken> findDefaultArgumentTokens( const vector<SourceToken>& listToken )
            {
                int32 depth = 0;
                for ( size_t tokenIndex = 0; tokenIndex < listToken.size(); ++tokenIndex )
                {
                    if ( depth == 0 && listToken[tokenIndex]._spelling == "=" )
                        return vector<SourceToken>( listToken.begin() + static_cast<ptrdiff_t>( tokenIndex + 1 ), listToken.end() );
                    depth += getBracketDelta( listToken[tokenIndex]._spelling );
                }
                return {};
            }

            /** @brief `clang_Cursor_Evaluate` 결과를 해제 전에 옮긴 값입니다. `_type` 가 정한 칸만 뜻이 있다(상수가 아니면 `CXEval_UnExposed`). */
            struct EvaluatedConstant
            {
                string           _text;
                uint64           _unsigned{ 0 };
                int64            _signed{ 0 };
                float64          _float{ 0.0 };
                CXEvalResultKind _type{ CXEval_UnExposed };
                bool             _bUnsigned{ false };
            };

            /** @brief clang 평가 결과를 읽고 해제하는 곳은 여기 하나다. 정수 · 실수 · 글 리터럴이 아니면 `CXEval_UnExposed` 입니다. */
            static EvaluatedConstant evaluate( const CXCursor expression )
            {
                EvaluatedConstant  evaluated;
                const CXEvalResult result = clang_Cursor_Evaluate( expression );
                if ( result == nullptr )
                    return evaluated;
                evaluated._type = clang_EvalResult_getKind( result );
                if ( evaluated._type == CXEval_Int )
                {
                    evaluated._bUnsigned = clang_EvalResult_isUnsignedInt( result ) != 0;
                    evaluated._unsigned  = static_cast<uint64>( clang_EvalResult_getAsUnsigned( result ) );
                    evaluated._signed    = static_cast<int64>( clang_EvalResult_getAsLongLong( result ) );
                }
                else if ( evaluated._type == CXEval_Float )
                {
                    evaluated._float = clang_EvalResult_getAsDouble( result );
                }
                else if ( evaluated._type == CXEval_StrLiteral && clang_EvalResult_getAsStr( result ) != nullptr )
                {
                    evaluated._text = string( clang_EvalResult_getAsStr( result ) );
                }
                else
                {
                    evaluated._type = CXEval_UnExposed;
                }
                clang_EvalResult_dispose( result );
                return evaluated;
            }

            /**
             * @brief clang 이 상수로 평가한 값을 런타임이 읽는 글로 돌려줍니다 — 정수(열거자 · 불리언 포함)는 십진 정수, 실수는 17 자리, 글은 그 바이트. 상수가 아니면 없음입니다.
             * @details 실수 17 자리는 float64 를 되읽으면 같은 값이다(`float32` 기본값도 넓힌 값이라 줄여도 같다). @p bTextOnly 면 글로 평가될 때만 돌려준다.
             */
            static optional<string> evaluateConstant( const CXCursor expression, const bool bTextOnly )
            {
                const EvaluatedConstant evaluated = evaluate( expression );
                const bool              bNumber   = bTextOnly == false && ( evaluated._type == CXEval_Int || evaluated._type == CXEval_Float );
                if ( bNumber == false )
                    return evaluated._type == CXEval_StrLiteral ? evaluated._text : optional<string>{};
                StringBuilder<constant::buffer::kMax64> number;
                if ( evaluated._type == CXEval_Float )
                    number.appendFormat( "%.17g", evaluated._float );
                else if ( evaluated._bUnsigned )
                    number.appendFormat( "%#", evaluated._unsigned );
                else
                    number.appendFormat( "%#", evaluated._signed );
                return number.toString();
            }

            /** @brief 식 아래에서 clang 이 글로 평가하는 첫 식의 글입니다. 글 리터럴을 받는 형식 변환(`string` 생성)은 바깥 식이 상수가 아니라 안쪽 리터럴을 읽는다. */
            static CXChildVisitResult stringValueVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_isExpression( clang_getCursorKind( cursor ) ) == 0 )
                    return CXChildVisit_Recurse;
                optional<string>& found = *static_cast<optional<string>*>( data );
                found                   = evaluateConstant( cursor, true );
                return found.has_value() ? CXChildVisit_Break : CXChildVisit_Recurse;
            }

            /** @brief 암시 변환 · 임시 객체 묶기(`UnexposedExpr`)와 함수꼴 변환(`T{ … }`)처럼 식 자식이 하나뿐인 감싸기를 벗깁니다. */
            static CXCursor skipImplicitWrapper( const CXCursor expression )
            {
                CXCursor current = expression;
                while ( true )
                {
                    const CXCursorKind       cursorKind = clang_getCursorKind( current );
                    const bool               bWrapper   = cursorKind == CXCursor_UnexposedExpr || cursorKind == CXCursor_CXXFunctionalCastExpr;
                    const ExpressionChildren children   = findExpressionChildren( current );
                    const bool               bOneChild  = children._count == 1;
                    if ( bWrapper == false || bOneChild == false )
                        return current;
                    current = children._last;
                }
            }

            /** @brief 템플릿 형식 @p canonical 의 첫 인자가 `char` 면 true 입니다(넓은 문자 글은 아니다). */
            static bool hasCharArgument( const CXType canonical )
            {
                const CXTypeKind characterType = clang_getCanonicalType( clang_Type_getTemplateArgumentAsType( canonical, 0 ) ).kind;
                return characterType == CXType_Char_S || characterType == CXType_Char_U;
            }

            /** @brief @p expression 이 @p canonicalTypeName 형식의 인자 없는 생성(`{}` · `T{}` · `T()`)인지 봅니다. 함수 호출(`makeDefault()`)은 아니다. */
            static bool isDefaultConstruction( const CXCursor expression, const string_view canonicalTypeName )
            {
                const CXCursor     inner      = skipImplicitWrapper( expression );
                const CXCursorKind cursorKind = clang_getCursorKind( inner );
                if ( CursorReader::makeCanonicalTypeName( clang_getCursorType( inner ) ) != canonicalTypeName )
                    return false;
                if ( cursorKind == CXCursor_InitListExpr )
                    return findExpressionChildren( inner )._count == 0;
                const bool bConstructorCall = cursorKind == CXCursor_CallExpr && clang_getCursorKind( clang_getCursorReferenced( inner ) ) == CXCursor_Constructor;
                return bConstructorCall && clang_Cursor_getNumArguments( inner ) == 0;
            }

            /** @brief 속성 자식의 커서를 모읍니다(`hasUnusedAttribute` 가 토큰을 읽는다). */
            static CXChildVisitResult attributeCollectVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) == CXCursor_UnexposedAttr )
                    static_cast<vector<CXCursor>*>( data )->push_back( cursor );
                return CXChildVisit_Continue;
            }

            static CXChildVisitResult baseDeclarationVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXBaseSpecifier )
                    return CXChildVisit_Continue;
                const CXCursor baseDecl = CursorReader::getBaseClassDeclaration( cursor );
                if ( clang_Cursor_isNull( baseDecl ) == 0 )
                    static_cast<vector<CXCursor>*>( data )->push_back( baseDecl );
                return CXChildVisit_Continue;
            }

            static CXChildVisitResult bodyMarkerVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXMethod || CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kReflectBodyMarkerFn ) == false )
                    return CXChildVisit_Continue;
                *static_cast<bool*>( data ) = CursorReader::findAnnotateAttribute( cursor, annotation::kReflectBodyAnnotation ).empty() == false;
                return CXChildVisit_Break;
            }
        };
    } // namespace

    bool CursorReader::isDeclaredByMacro( const CXCursor cursor )
    {
        // 범위의 끝은 libclang 이 전개의 끝으로 옮겨 주므로 견주지 않는다. 이름 토큰의 자리를 쓴다.
        const CursorReaderInternal::ExpansionPoint start = CursorReaderInternal::getExpansionPoint( clang_getRangeStart( clang_getCursorExtent( cursor ) ) );
        const CursorReaderInternal::ExpansionPoint name  = CursorReaderInternal::getExpansionPoint( clang_getCursorLocation( cursor ) );
        return start._offset == name._offset && clang_File_isEqual( start._file, name._file ) != 0;
    }

    optional<float64> CursorReader::evaluateNumber( const CXCursor expression, const bool bIntegerOnly )
    {
        const CursorReaderInternal::EvaluatedConstant evaluated = CursorReaderInternal::evaluate( expression );
        if ( evaluated._type == CXEval_Int )
            return evaluated._bUnsigned ? static_cast<float64>( evaluated._unsigned ) : static_cast<float64>( evaluated._signed );
        if ( evaluated._type == CXEval_Float && bIntegerOnly == false )
            return evaluated._float;
        return {};
    }

    optional<string> CursorReader::evaluateText( const CXCursor expression )
    {
        return CursorReaderInternal::evaluateConstant( expression, true );
    }

    string CursorReader::takeString( const CXString cxString )
    {
        string      result;
        const utf8* pText = clang_getCString( cxString );
        if ( pText != nullptr )
            result = pText;
        clang_disposeString( cxString );
        return result;
    }

    bool CursorReader::isStringEqual( const CXString cxString, const string_view target )
    {
        const utf8* pText  = clang_getCString( cxString );
        const bool  bEqual = ( pText != nullptr && string_view( pText ) == target );
        clang_disposeString( cxString );
        return bEqual;
    }

    string CursorReader::getCursorSpelling( const CXCursor cursor )
    {
        return takeString( clang_getCursorSpelling( cursor ) );
    }

    string CursorReader::makeSourceSite( const CXCursor cursor )
    {
        CXFile file = nullptr;
        uint32 line = 0;
        clang_getExpansionLocation( clang_getCursorLocation( cursor ), &file, &line, nullptr, nullptr );
        return ParsedHeader::makeSourceSite( takeString( clang_getFileName( file ) ), line );
    }

    string CursorReader::makeFullyQualifiedName( const CXCursor cursor )
    {
        return CursorReaderInternal::joinSemanticScopes( cursor, CursorReaderInternal::ScopeJoin::All );
    }

    string CursorReader::makeNestedTypeName( const CXCursor cursor )
    {
        return CursorReaderInternal::joinSemanticScopes( cursor, CursorReaderInternal::ScopeJoin::EnclosingTypes );
    }

    string CursorReader::getTypeSpelling( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( clang_getNonReferenceType( type ) );
        if ( canonical.kind == CXType_Enum )
        {
            const CXCursor     declaration = clang_getTypeDeclaration( canonical );
            const CXCursorKind ownerType   = clang_getCursorKind( clang_getCursorSemanticParent( declaration ) );
            const bool         bNested     = ownerType == CXCursor_ClassDecl || ownerType == CXCursor_StructDecl || ownerType == CXCursor_UnionDecl;
            if ( bNested )
                return makeNestedTypeName( declaration );
        }
        return takeString( clang_getTypeSpelling( type ) );
    }

    string CursorReader::getTypeIdentity( const CXType type )
    {
        const CXType   canonical   = clang_getCanonicalType( type );
        const CXCursor declaration = clang_getTypeDeclaration( canonical );
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return {};
        const CXCursor specialized = clang_getSpecializedCursorTemplate( declaration );
        return CursorReaderInternal::joinSemanticScopes( clang_Cursor_isNull( specialized ) == 0 ? specialized : declaration, CursorReaderInternal::ScopeJoin::SkipInlineNamespace );
    }

    bool CursorReader::containsTypeIdentity( const CXType type, const string_view identity )
    {
        const CXType canonical = clang_getCanonicalType( type );
        if ( canonical.kind == CXType_ConstantArray )
            return containsTypeIdentity( clang_getArrayElementType( canonical ), identity );
        if ( getTypeIdentity( canonical ) == identity )
            return true;
        const int32 argumentCount = clang_Type_getNumTemplateArguments( canonical );
        for ( int32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            const CXType argumentType = clang_Type_getTemplateArgumentAsType( canonical, static_cast<uint32>( argumentIndex ) );
            if ( argumentType.kind != CXType_Invalid && containsTypeIdentity( argumentType, identity ) )
                return true;
        }
        return false;
    }

    bool CursorReader::isTextStringType( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( type );
        return VectorUtil::contains( typeidentity::kArrStringTemplate, getTypeIdentity( canonical ) ) && CursorReaderInternal::hasCharArgument( canonical );
    }

    bool CursorReader::isTextViewType( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( clang_getNonReferenceType( type ) );
        return getTypeIdentity( canonical ) == typeidentity::kStringView && CursorReaderInternal::hasCharArgument( canonical );
    }

    string CursorReader::makeCanonicalTypeName( const CXType type )
    {
        string spelling = takeString( clang_getTypeSpelling( clang_getCanonicalType( clang_getNonReferenceType( type ) ) ) );
        if ( StringUtil::startsWith( spelling, "const " ) )
            spelling.erase( 0, 6 );
        return spelling;
    }

    bool CursorReader::isNameFieldType( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( type );
        const string identity  = getTypeIdentity( canonical );
        if ( isTextStringType( canonical ) || VectorUtil::contains( typeidentity::kArrNameFieldType, identity ) )
            return true;
        if ( VectorUtil::contains( typeidentity::kArrVectorTemplate, identity ) == false )
            return false;
        const CXType elementType = clang_Type_getTemplateArgumentAsType( canonical, 0 );
        return elementType.kind != CXType_Invalid && ( isTextStringType( elementType ) || VectorUtil::contains( typeidentity::kArrNameFieldType, getTypeIdentity( elementType ) ) );
    }

    string CursorReader::getTemplateArgumentSpelling( const CXType type, const uint32 index )
    {
        const CXType argumentType = clang_Type_getTemplateArgumentAsType( type, index );
        if ( argumentType.kind == CXType_Invalid )
            return {};
        return takeString( clang_getTypeSpelling( argumentType ) );
    }

    CXCursor CursorReader::getBaseClassDeclaration( const CXCursor baseSpecifier )
    {
        return getTypeDefinition( clang_getCursorType( baseSpecifier ) );
    }

    vector<CXCursor> CursorReader::collectBaseDeclarations( const CXCursor record )
    {
        vector<CXCursor> listBase;
        clang_visitChildren( record, CursorReaderInternal::baseDeclarationVisitor, &listBase );
        if ( listBase.empty() )
        {
            // 묵시적 인스턴스(`XxxPort<Owner>`)는 libclang 방문자가 자식을 주지 않는다. 기반이 인자와 무관한 템플릿 본체에서 읽는다.
            const CXCursor specialized = clang_getSpecializedCursorTemplate( record );
            if ( clang_Cursor_isNull( specialized ) == 0 )
                clang_visitChildren( specialized, CursorReaderInternal::baseDeclarationVisitor, &listBase );
        }
        return listBase;
    }

    CXCursor CursorReader::getTypeDefinition( const CXType type )
    {
        const CXCursor declaration = clang_getTypeDeclaration( clang_getCanonicalType( type ) );
        const CXCursor definition  = clang_getCursorDefinition( declaration );
        return clang_Cursor_isNull( definition ) != 0 ? declaration : definition;
    }

    vector<CXCursor> CursorReader::collectEnumerators( const CXCursor enumCursor, vector<ParsedEnumeratorInfo>& outListEnumerator )
    {
        CursorReaderInternal::EnumeratorCollector collector{ &outListEnumerator, {} };
        clang_visitChildren( enumCursor, CursorReaderInternal::enumeratorCollectorVisitor, &collector );
        return std::move( collector._listCursor );
    }

    string CursorReader::resolveCountEnumerator( const string_view annotatedCount, const vector<ParsedEnumeratorInfo>& listEnumerator, const bool bIsBitFlag )
    {
        if ( annotatedCount.empty() == false )
            return string( annotatedCount );
        // 끝 열거자 `Count` 는 손으로 적지 않아도 개수 표식이다(magic_enum · 언리얼 `MAX` 관례, Core `EnumArray` 도 같은 열거자를 개수로 읽는다).
        // 비트 플래그의 `Count` 는 개수가 아니다.
        const bool bTrailingCount = listEnumerator.empty() == false && listEnumerator.back()._name == annotation::kCountEnumerator;
        return ( bTrailingCount && bIsBitFlag == false ) ? string( annotation::kCountEnumerator ) : string();
    }

    string CursorReader::findAnnotateAttribute( const CXCursor cursor, const string_view prefix )
    {
        CursorReaderInternal::AttributeSearch search{ prefix, {} };
        clang_visitChildren( cursor, CursorReaderInternal::attributeSearchVisitor, &search );
        return std::move( search._spelling );
    }

    string CursorReader::readMarker( const CXCursor cursor, const ReflectAnnotationDesc& desc )
    {
        if ( clang_getCursorKind( cursor ) != CXCursor_StaticAssert )
            return {};
        string literal;
        clang_visitChildren( cursor, CursorReaderInternal::stringLiteralVisitor, &literal );
        string spelling = CursorReaderInternal::unescapeLiteralSpelling( literal );
        if ( StringUtil::startsWith( spelling, desc._pPrefix ) == false )
            spelling.clear();
        return spelling;
    }

    string CursorReader::findPreviousSiblingMarker( const CXCursor declaration, const ReflectAnnotationDesc& desc )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return {};
        const CXCursor                      definition = clang_getCursorDefinition( declaration );
        CursorReaderInternal::SiblingSearch search{};
        search._target       = clang_Cursor_isNull( definition ) == 0 ? definition : declaration;
        search._previous     = clang_getNullCursor();
        search._found        = clang_getNullCursor();
        search._bHasPrevious = SW_FALSE;
        search._bFound       = SW_FALSE;
        clang_visitChildren( clang_getCursorLexicalParent( search._target ), CursorReaderInternal::siblingSearchVisitor, &search );
        if ( search._bFound == SW_FALSE || clang_Cursor_isNull( search._found ) != 0 )
            return {};
        return readMarker( search._found, desc );
    }

    bool CursorReader::isReflectedRecord( const CXCursor declaration )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return false;
        const CXCursor definition = clang_getCursorDefinition( declaration );
        if ( clang_Cursor_isNull( definition ) != 0 )
            return false; // 정의를 못 보는 선언(전방 선언만)은 본문 표식을 볼 수 없다
        bool bBody = false;
        clang_visitChildren( definition, CursorReaderInternal::bodyMarkerVisitor, &bBody );
        return bBody;
    }

    PCHDeclarations::PCHDeclarations( string pchPath )
        : _pchPath{ std::move( pchPath ) }
        , _index{ nullptr }
        , _translationUnit{ nullptr }
    {
    }

    PCHDeclarations::~PCHDeclarations()
    {
        if ( _translationUnit != nullptr )
            clang_disposeTranslationUnit( _translationUnit );
        if ( _index != nullptr )
            clang_disposeIndex( _index );
    }

    CXCursor PCHDeclarations::getRootCursor() const
    {
        if ( _pchPath.empty() )
            return clang_getNullCursor();
        if ( _index == nullptr )
        {
            _index                  = clang_createIndex( 0, 0 );
            const CXErrorCode error = clang_createTranslationUnit2( _index, _pchPath.c_str(), &_translationUnit );
            if ( error != CXError_Success )
                SW_LOG_ERROR_ID( "PCHDeclarations.OpenFailed", "Could not open the PCH %# to look up a declaration (libclang error %#).", _pchPath, static_cast<int32>( error ) );
        }
        return _translationUnit != nullptr ? clang_getTranslationUnitCursor( _translationUnit ) : clang_getNullCursor();
    }

    SourceTokenReader::SourceTokenReader( const CXTranslationUnit translationUnit )
        : _translationUnit{ translationUnit }
        , _mapFileToToken{}
    {
    }

    SourceTokenReader::~SourceTokenReader()
    {
        for ( const auto& [file, tokens] : _mapFileToToken )
        {
            clang_disposeTokens( _translationUnit, tokens._pToken, tokens._count );
        }
    }

    SourceTokenReader::FileTokens SourceTokenReader::readFileTokens( const CXFile file ) const
    {
        const auto [iter, bInserted] = _mapFileToToken.emplace( file, FileTokens{} );
        if ( bInserted == false )
            return iter->second;
        size_t size = 0;
        if ( clang_getFileContents( _translationUnit, file, &size ) == nullptr )
            return iter->second;
        const CXSourceRange wholeFile = clang_getRange( clang_getLocationForOffset( _translationUnit, file, 0 ), clang_getLocationForOffset( _translationUnit, file, static_cast<uint32>( size ) ) );
        clang_tokenize( _translationUnit, wholeFile, &iter->second._pToken, &iter->second._count );
        return iter->second;
    }

    vector<SourceTokenReader::SourceToken> SourceTokenReader::readTokens( const CXCursor cursor ) const
    {
        vector<SourceToken>                        listToken;
        const CXSourceRange                        extent = clang_getCursorExtent( cursor );
        const CursorReaderInternal::ExpansionPoint start  = CursorReaderInternal::getExpansionPoint( clang_getRangeStart( extent ) );
        const CursorReaderInternal::ExpansionPoint end    = CursorReaderInternal::getExpansionPoint( clang_getRangeEnd( extent ) );
        if ( start._file == nullptr || clang_File_isEqual( start._file, end._file ) == 0 )
            return listToken;

        const FileTokens tokens    = readFileTokens( start._file );
        const CXToken*   pTokenEnd = tokens._pToken + tokens._count;
        const CXToken*   pFirst    = std::lower_bound<const CXToken*>( tokens._pToken, pTokenEnd, start._offset, [this]( const CXToken& token, const uint32 offset )
        { return CursorReaderInternal::getExpansionPoint( clang_getTokenLocation( _translationUnit, token ) )._offset < offset; } );
        // 끝에 걸친 토큰까지 준다. `clang_tokenize` 에 이 범위를 넘긴 것과 같은 토큰이다(빈 범위도 첫 토큰은 나온다).
        for ( const CXToken* pToken = pFirst; pToken != pTokenEnd; ++pToken )
        {
            listToken.push_back( SourceToken{ CursorReader::takeString( clang_getTokenSpelling( _translationUnit, *pToken ) ), clang_getTokenKind( *pToken ) } );
            if ( CursorReaderInternal::getExpansionPoint( clang_getRangeEnd( clang_getTokenExtent( _translationUnit, *pToken ) ) )._offset >= end._offset )
                break;
        }
        return listToken;
    }

    bool SourceTokenReader::isSpelledInSource( const CXCursor cursor, const string& name ) const
    {
        for ( const SourceToken& token : readTokens( cursor ) )
        {
            if ( token._type == CXToken_Identifier && token._spelling == name )
                return true;
        }
        return false;
    }

    string SourceTokenReader::readDefaultArgument( const CXCursor parameterCursor ) const
    {
        const vector<SourceToken> listToken = CursorReaderInternal::findDefaultArgumentTokens( readTokens( parameterCursor ) );
        return CursorReaderInternal::joinTokens( listToken, 0, listToken.size() );
    }

    optional<string> SourceTokenReader::evaluateDefaultArgument( const CXCursor parameterCursor, const string_view canonicalTypeName ) const
    {
        // 기본 인자 식은 인자 선언의 마지막 식 자식이다(앞의 자식은 형식 참조).
        const CXCursor expression = CursorReaderInternal::findExpressionChildren( parameterCursor )._last;
        if ( clang_Cursor_isNull( expression ) != 0 )
            return {};
        optional<string> value = CursorReaderInternal::evaluateConstant( expression, false );
        if ( value.has_value() )
            return value;
        // 글 리터럴 하나를 받아 인자 형식으로 바꾸는 식(`const string& prefix = "hp"`)은 바깥이 상수가 아니다 — 식이 리터럴 토큰 하나일 때만 안쪽 글을 읽는다.
        const vector<SourceToken> listToken       = CursorReaderInternal::findDefaultArgumentTokens( readTokens( parameterCursor ) );
        const bool                bOneTextLiteral = listToken.size() == 1 && listToken[0]._type == CXToken_Literal && listToken[0]._spelling.find( '"' ) != string::npos;
        if ( bOneTextLiteral )
        {
            clang_visitChildren( expression, CursorReaderInternal::stringValueVisitor, &value );
            return value;
        }
        if ( CursorReaderInternal::isDefaultConstruction( expression, canonicalTypeName ) )
            return string();
        return {};
    }

    bool SourceTokenReader::hasStringLiteralDefault( const CXCursor fieldCursor, const string& name ) const
    {
        const vector<SourceToken> listToken = readTokens( fieldCursor );
        const size_t              nameIndex = CursorReaderInternal::findTopLevelName( listToken, name );
        if ( nameIndex + 1 >= listToken.size() )
            return false;
        const string& nextSpelling = listToken[nameIndex + 1]._spelling;
        if ( nextSpelling != "=" && nextSpelling != "{" )
            return false;
        for ( size_t tokenIndex = nameIndex + 2; tokenIndex < listToken.size(); ++tokenIndex )
        {
            const SourceToken& token = listToken[tokenIndex];
            if ( token._type != CXToken_Literal )
                continue;
            // 접두사(`u8`)가 붙어도 따옴표부터 본다. `""` 은 비어 있어 데이터를 가리키지 않는다.
            const size_t quote = token._spelling.find( '"' );
            if ( quote != string::npos && token._spelling.size() - quote > 2 )
                return true;
        }
        return false;
    }

    bool SourceTokenReader::hasEnumeratorDefault( const CXCursor fieldCursor, const string& name, const string& enumerator ) const
    {
        const vector<SourceToken> listToken = readTokens( fieldCursor );
        // 이름 바로 뒤 토큰(`=` · `{`)의 다음부터가 초기값이다. 이름을 못 찾으면 시작이 끝을 넘어 돌지 않는다.
        for ( size_t tokenIndex = CursorReaderInternal::findTopLevelName( listToken, name ) + 2; tokenIndex < listToken.size(); ++tokenIndex )
        {
            const SourceToken& token       = listToken[tokenIndex];
            const bool         bEnumerator = token._type == CXToken_Identifier && token._spelling == enumerator;
            if ( bEnumerator && listToken[tokenIndex - 1]._spelling == "::" )
                return true;
        }
        return false;
    }

    vector<string> SourceTokenReader::readEventParameterNames( const CXCursor fieldCursor ) const
    {
        vector<SourceToken> listToken = readTokens( fieldCursor );
        auto                findStart = [&listToken]() -> size_t
        {
            for ( size_t tokenIndex = 0; tokenIndex + 1 < listToken.size(); ++tokenIndex )
            {
                if ( listToken[tokenIndex]._spelling == annotation::kEventTemplateLeaf && listToken[tokenIndex + 1]._spelling == "<" )
                    return tokenIndex + 2;
            }
            return listToken.size();
        };
        size_t cursorIndex = findStart();
        if ( cursorIndex == listToken.size() )
        {
            const CXCursor aliasDeclaration = clang_getTypeDeclaration( clang_getCursorType( fieldCursor ) );
            if ( clang_Cursor_isNull( aliasDeclaration ) == 0 )
            {
                listToken   = readTokens( aliasDeclaration );
                cursorIndex = findStart();
            }
        }

        // 반환 타입 뒤의 첫 `(` 부터 짝이 맞는 `)` 까지가 인자 목록이다.
        while ( cursorIndex < listToken.size() && listToken[cursorIndex]._spelling != "(" )
        {
            ++cursorIndex;
        }
        vector<string> listName;
        if ( cursorIndex >= listToken.size() )
            return listName;

        int32  depth      = 0;
        size_t chunkStart = cursorIndex + 1;
        for ( size_t tokenIndex = cursorIndex; tokenIndex < listToken.size(); ++tokenIndex )
        {
            const string& spelling  = listToken[tokenIndex]._spelling;
            const int32   delta     = CursorReaderInternal::getBracketDelta( spelling );
            const bool    bChunkEnd = spelling == "," || ( delta < 0 && spelling == ")" );
            if ( depth == 1 && bChunkEnd )
            {
                if ( tokenIndex > chunkStart )
                    listName.push_back( CursorReaderInternal::findParameterName( listToken, chunkStart, tokenIndex ) );
                chunkStart = tokenIndex + 1;
            }
            depth += delta;
            if ( depth == 0 )
                break;
        }
        return listName;
    }

    bool SourceTokenReader::hasUnusedAttribute( const CXCursor cursor ) const
    {
        vector<CXCursor> listAttribute;
        clang_visitChildren( cursor, CursorReaderInternal::attributeCollectVisitor, &listAttribute );
        for ( const CXCursor attribute : listAttribute )
        {
            for ( const SourceToken& token : readTokens( attribute ) )
            {
                if ( VectorUtil::contains( annotation::kArrUnusedAttribute, token._spelling ) )
                    return true;
            }
        }
        return false;
    }
} // namespace sw
