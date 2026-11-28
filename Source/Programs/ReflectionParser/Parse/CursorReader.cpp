#include "pch.h"

#include "Programs/ReflectionParser/Parse/CursorReader.h"

#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"

namespace sw
{
    namespace
    {
        struct CursorReaderInternal
        {
            /** @brief @p cursor 에서 번역 단위까지 의미 부모의 이름을 바깥부터 `::` 로 잇습니다. 이름 없는 범위는 건너뛰고, @p bSkipInlineNamespace 면 인라인 이름공간도 건너뜁니다. */
            static string joinSemanticScopes( const CXCursor cursor, const bool bSkipInlineNamespace )
            {
                vector<string> listPart;
                for ( CXCursor current = cursor; clang_Cursor_isNull( current ) == 0 && clang_getCursorKind( current ) != CXCursor_TranslationUnit;
                      current          = clang_getCursorSemanticParent( current ) )
                {
                    const bool bSkip    = bSkipInlineNamespace && clang_getCursorKind( current ) == CXCursor_Namespace && clang_Cursor_isInlineNamespace( current ) != 0;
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
                return string( joined.view() );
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
                // 밑바탕이 부호 없는 enum 은 부호 없는 값으로 읽는다 — `clang_getEnumConstantDeclValue` 는 늘 부호 있게 넓혀 `uint8` 의 200 이
                // -56 이 된다(생성 코드는 컴파일러 식으로 내므로 맞지만, `--dump` 와 파서 안의 판단이 이 값을 본다).
                const CXType integerType = clang_getCanonicalType( clang_getEnumDeclIntegerType( parent ) );
                const bool   bUnsigned   = integerType.kind == CXType_Bool || integerType.kind == CXType_Char_U || integerType.kind == CXType_UChar ||
                                       integerType.kind == CXType_UShort || integerType.kind == CXType_UInt || integerType.kind == CXType_ULong ||
                                       integerType.kind == CXType_ULongLong;
                enumerator._value               = bUnsigned ? static_cast<int64>( clang_getEnumConstantDeclUnsignedValue( cursor ) ) : clang_getEnumConstantDeclValue( cursor );
                EnumeratorCollector* pCollector = static_cast<EnumeratorCollector*>( data );
                pCollector->_pListEnumerator->push_back( std::move( enumerator ) );
                pCollector->_listCursor.push_back( cursor );
                return CXChildVisit_Continue;
            }
        };
    } // namespace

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

    string CursorReader::makeFullyQualifiedName( const CXCursor cursor )
    {
        return CursorReaderInternal::joinSemanticScopes( cursor, false );
    }

    string CursorReader::getTypeIdentity( const CXType type )
    {
        const CXType   canonical   = clang_getCanonicalType( type );
        const CXCursor declaration = clang_getTypeDeclaration( canonical );
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return {};
        const CXCursor specialized = clang_getSpecializedCursorTemplate( declaration );
        return CursorReaderInternal::joinSemanticScopes( clang_Cursor_isNull( specialized ) == 0 ? specialized : declaration, true );
    }

    bool CursorReader::containsTypeIdentity( const CXType type, const string_view identity )
    {
        const CXType canonical = clang_getCanonicalType( type );
        if ( canonical.kind == CXType_ConstantArray )
            return containsTypeIdentity( clang_getArrayElementType( canonical ), identity );
        if ( getTypeIdentity( canonical ) == identity )
            return true;
        const int32 argCount = clang_Type_getNumTemplateArguments( canonical );
        for ( int32 argIndex = 0; argIndex < argCount; ++argIndex )
        {
            const CXType argType = clang_Type_getTemplateArgumentAsType( canonical, static_cast<uint32>( argIndex ) );
            if ( argType.kind != CXType_Invalid && containsTypeIdentity( argType, identity ) )
                return true;
        }
        return false;
    }

    bool CursorReader::isTextStringType( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( type );
        if ( isAnyIdentity( getTypeIdentity( canonical ), typeidentity::kArrStringTemplate ) == false )
            return false;
        const CXTypeKind characterKind = clang_getCanonicalType( clang_Type_getTemplateArgumentAsType( canonical, 0 ) ).kind;
        return characterKind == CXType_Char_S || characterKind == CXType_Char_U;
    }

    bool CursorReader::isNameFieldType( const CXType type )
    {
        const CXType canonical = clang_getCanonicalType( type );
        const string identity  = getTypeIdentity( canonical );
        if ( isTextStringType( canonical ) || isAnyIdentity( identity, typeidentity::kArrNameFieldType ) )
            return true;
        if ( isAnyIdentity( identity, typeidentity::kArrVectorTemplate ) == false )
            return false;
        const CXType elementType = clang_Type_getTemplateArgumentAsType( canonical, 0 );
        return elementType.kind != CXType_Invalid && ( isTextStringType( elementType ) || isAnyIdentity( getTypeIdentity( elementType ), typeidentity::kArrNameFieldType ) );
    }

    string CursorReader::getTemplateArgumentSpelling( const CXType type, const uint32 index )
    {
        const CXType argType = clang_Type_getTemplateArgumentAsType( type, index );
        if ( argType.kind == CXType_Invalid )
            return {};
        return takeString( clang_getTypeSpelling( argType ) );
    }

    string CursorReader::makeMemberOwnerName( const string_view ownerFQN, const string_view memberName )
    {
        StringBuilder<constant::buffer::kMax1024> b;
        b.appendFormat( "%#::%#", ownerFQN, memberName );
        return string( b.view() );
    }

    CXCursor CursorReader::getBaseClassDeclaration( const CXCursor baseSpecifier )
    {
        return clang_getTypeDeclaration( clang_getCanonicalType( clang_getCursorType( baseSpecifier ) ) );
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
} // namespace sw
