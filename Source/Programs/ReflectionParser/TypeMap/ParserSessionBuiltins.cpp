#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ContainerKind.h"
#include "Core/ReflectionSchema/ReflectBuiltinTraits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Emit/CodeEmit.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/ContainerTypeMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

#include "sw/config/ConfigConstants.h"

// Layout 칸의 멤버 목록 — `f32(_x,_y)` 는 토큰 붙이기로 `SW_BUILTIN_LAYOUT_MEMBERS_f32(_x,_y)` 가 되어 `"_x,_y"` 를 낸다(모양은 `SW_BUILTIN_LAYOUT_KIND_*`).
#define SW_BUILTIN_LAYOUT_MEMBERS_none       ""
#define SW_BUILTIN_LAYOUT_MEMBERS_num        ""
#define SW_BUILTIN_LAYOUT_MEMBERS_angle      ""
#define SW_BUILTIN_LAYOUT_MEMBERS_ticks      ""
#define SW_BUILTIN_LAYOUT_MEMBERS_f32( ... ) #__VA_ARGS__
#define SW_BUILTIN_LAYOUT_MEMBERS_i32( ... ) #__VA_ARGS__

namespace sw
{
    namespace
    {
        /**
         * @brief 내장 표(`Core/ReflectionSchema/ReflectBuiltins.xxx`)를 파서에 컴파일한 줄들과 그 칸 규칙입니다.
         * @details 표는 X-macro 로 펼쳐 상수 배열이 된다. 모르는 Layout 철자 · 컨테이너 종류 · 역할 이름은 펼친 식이 컴파일되지 않고, 칸끼리의 규칙은 아래 `static_assert` 가 본다.
         *          틀린 줄은 파서 빌드가 멈춰 생성 코드가 틀린 표로 나가지 않는다(언리얼 UHT 가 엔진 형식 표를 코드로 드는 것과 같은 자리).
         */
        struct ParserSessionBuiltinsInternal
        {
            // Roles 칸 철자(`Interp|State` · `State|Fixed`)를 식으로 읽게 하는 비트입니다. TYPE 줄은 Interp · State, CONTAINER 줄은 State · Fixed 만 받는다.
            static constexpr uint32 None   = 0;
            static constexpr uint32 Interp = static_cast<uint32>( ReflectBuiltinRole::Interp );
            static constexpr uint32 State  = static_cast<uint32>( ReflectBuiltinRole::State );
            static constexpr uint32 Fixed  = 1u << 2;

            static constexpr uint32      kTypeRoleMask      = Interp | State;
            static constexpr uint32      kContainerRoleMask = State | Fixed;
            static constexpr const utf8* kTextConvNumber    = "num";
            static constexpr const utf8* kTextConvPacked    = "packed"; ///< 압축 타입(`PackedValueTraits` 의 성분 규칙)
            static constexpr const utf8* kTextConvNone      = "none";
            static constexpr const utf8* kWidgetPacked      = "Packed"; ///< 성분 실수로 편집한다 — `PackedValueTraits` 가 있어야 하니 글 처리기도 packed 여야 한다
            static constexpr const utf8* kSkipNamespace     = "-";
            static constexpr const utf8* kSkipAlias         = "_";

            /** @brief TYPE 줄 하나입니다. 칸 글은 표의 철자 그대로다. */
            struct TypeRow
            {
                const utf8*          _pCanonical;
                const utf8*          _pCppType;
                const utf8*          _pTextConv;
                const utf8*          _pNamespace; ///< `-` 면 네임스페이스 없음
                const utf8*          _pWidget;
                const utf8*          _pLayoutMember; ///< f32 · i32 의 멤버 이름을 쉼표로 이은 글. 그 밖의 모양은 빈 글
                const utf8*          _pAlias;        ///< 별칭을 쉼표로 이은 글. 없으면 `_`
                uint32               _roles;
                ReflectBuiltinLayout _layout;
            };

            /** @brief CONTAINER 줄 하나입니다. */
            struct ContainerRow
            {
                const utf8*   _pMatch;
                const utf8*   _pWrapperStem;
                uint32        _roles;
                ContainerKind _kind;
            };

            static constexpr TypeRow kArrTypeRow[] = {
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, TextConv, Ns, Widget, Layout, Roles, ... ) \
    { #Canon, #CppType, #TextConv, #Ns, #Widget, SW_BUILTIN_LAYOUT_MEMBERS_##Layout, #__VA_ARGS__, Roles, SW_BUILTIN_LAYOUT_KIND_##Layout },
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
            };

            static constexpr ContainerRow kArrContainerRow[] = {
#define SW_REFLECT_BUILTIN_TYPE( ... )
#define SW_REFLECT_BUILTIN_CONTAINER( Match, Kind, WrapperStem, Roles ) { #Match, #WrapperStem, Roles, ContainerKind::Kind },
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
            };

            static constexpr bool isSame( const utf8* pLeft, const utf8* pRight ) { return string_view( pLeft ) == string_view( pRight ); }

            /**
             * @brief TYPE 줄의 칸이 서로 맞는지입니다. 글 처리기는 num · packed · none, Interp 는 섞는 길이 있는 모양(num · f32 · angle)에만,
             *        Widget=Packed 는 글 처리기 packed 에만, f32 · i32 는 멤버가 하나 이상이다. 같은 규칙을 엔진도 컴파일 때 본다(`ReflectedValue.cpp`).
             */
            static constexpr bool isValidTypeRow( const TypeRow& row )
            {
                const bool bKnownTextConv = isSame( row._pTextConv, kTextConvNumber ) || isSame( row._pTextConv, kTextConvPacked ) || isSame( row._pTextConv, kTextConvNone );
                const bool bKnownRoles    = ( row._roles & ~kTypeRoleMask ) == 0;
                const bool bInterpLayout  = row._layout == ReflectBuiltinLayout::Number || row._layout == ReflectBuiltinLayout::Float32 || row._layout == ReflectBuiltinLayout::Angle;
                const bool bInterpOk      = ( row._roles & Interp ) == 0 || bInterpLayout;
                const bool bWidgetOk      = isSame( row._pWidget, kWidgetPacked ) == false || isSame( row._pTextConv, kTextConvPacked );
                const bool bMemberLayout  = row._layout == ReflectBuiltinLayout::Float32 || row._layout == ReflectBuiltinLayout::Int32;
                const bool bMembersOk     = bMemberLayout == ( string_view( row._pLayoutMember ).empty() == false );
                return bKnownTextConv && bKnownRoles && bInterpOk && bWidgetOk && bMembersOk;
            }

            /** @brief CONTAINER 줄의 칸이 서로 맞는지입니다. 종류는 Sequence · Map, State 는 시퀀스에만(상태 직렬화 · 해시가 원소 차례대로 싣는다). */
            static constexpr bool isValidContainerRow( const ContainerRow& row )
            {
                const bool bKnownKind  = row._kind == ContainerKind::Sequence || row._kind == ContainerKind::Map;
                const bool bKnownRoles = ( row._roles & ~kContainerRoleMask ) == 0;
                const bool bStateOk    = ( row._roles & State ) == 0 || row._kind == ContainerKind::Sequence;
                return bKnownKind && bKnownRoles && bStateOk;
            }

            /** @brief 같은 래퍼 줄기의 줄은 종류 · 역할이 같은지입니다 — 래퍼 하나가 두 모양을 가질 수 없다. */
            template <size_t N>
            static constexpr bool isOneShapePerWrapper( const ContainerRow ( &arrRow )[N] )
            {
                for ( size_t first = 0; first < N; ++first )
                {
                    for ( size_t second = first + 1; second < N; ++second )
                    {
                        const bool bSameStem  = isSame( arrRow[first]._pWrapperStem, arrRow[second]._pWrapperStem );
                        const bool bSameShape = arrRow[first]._kind == arrRow[second]._kind && arrRow[first]._roles == arrRow[second]._roles;
                        if ( bSameStem && bSameShape == false )
                            return false;
                    }
                }
                return true;
            }

            /** @brief C 고정 배열(`T _arr[N]`)이 타는 `array` 줄이 고정 시퀀스인지입니다(`ContainerTreeBuilder`). 아니면 C 배열이 다른 래퍼로 실린다. */
            template <size_t N>
            static constexpr bool hasFixedArrayRow( const ContainerRow ( &arrRow )[N] )
            {
                for ( const ContainerRow& row : arrRow )
                {
                    if ( isSame( row._pMatch, annotation::kFixedArrayTypeName ) )
                        return row._kind == ContainerKind::Sequence && ( row._roles & Fixed ) != 0;
                }
                return false;
            }

            template <typename TRow, size_t N>
            static constexpr bool areAllValid( const TRow ( &arrRow )[N], bool ( *isValid )( const TRow& ) )
            {
                for ( const TRow& row : arrRow )
                {
                    if ( isValid( row ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 쉼표로 이은 칸 글(`"_x,_y"` · `"signed char, int8_t"`)을 나눕니다. 꺾쇠 안의 쉼표는 나누지 않고, 빈 자리 표시 `_` 는 뺍니다. */
            static vector<string> splitList( const utf8* pText )
            {
                vector<string> listItem = TypeSpelling::splitCommaRespectingAngles( pText );
                VectorUtil::removeIf( listItem, []( const string& item )
                { return item.empty() || item == kSkipAlias; } );
                return listItem;
            }

            static string_view getNamespace( const TypeRow& row ) { return isSame( row._pNamespace, kSkipNamespace ) ? string_view{} : string_view( row._pNamespace ); }

            /**
             * @brief 런타임 레지스트리에 올릴 별칭 목록입니다. 네임스페이스가 있으면 한정 이름도 함께 올립니다.
             * @details 공백이 든 별칭(`unsigned int`)이나 이미 한정된 별칭(`sw::string`)은 한정하지 않습니다.
             */
            static vector<string> makeRegistryAliases( const TypeRow& row )
            {
                const string_view nameSpace = getNamespace( row );
                vector<string>    listAlias;
                if ( nameSpace.empty() == false )
                    listAlias.push_back( TypeSpelling::joinScope( nameSpace, row._pCanonical ) );
                for ( const string& alias : splitList( row._pAlias ) )
                {
                    listAlias.push_back( alias );
                    const bool bQualifiable = nameSpace.empty() == false && TypeSpelling::isQualified( alias ) == false && alias.find( ' ' ) == string::npos;
                    if ( bQualifiable )
                        listAlias.push_back( TypeSpelling::joinScope( nameSpace, alias ) );
                }
                return listAlias;
            }
        };

        using Builtins = ParserSessionBuiltinsInternal;

        static_assert( Builtins::areAllValid( Builtins::kArrTypeRow, &Builtins::isValidTypeRow ), "a ReflectBuiltins.xxx TYPE row breaks a column rule (isValidTypeRow)" );
        static_assert( Builtins::areAllValid( Builtins::kArrContainerRow, &Builtins::isValidContainerRow ), "a ReflectBuiltins.xxx CONTAINER row breaks a column rule (isValidContainerRow)" );
        static_assert( Builtins::isOneShapePerWrapper( Builtins::kArrContainerRow ), "two ReflectBuiltins.xxx CONTAINER rows share a wrapper but differ in kind or roles - one wrapper has one shape" );
        static_assert( Builtins::hasFixedArrayRow( Builtins::kArrContainerRow ), "ReflectBuiltins.xxx needs a CONTAINER row 'array' with kind Sequence and the Fixed role (C arrays use it)" );

        // 검사가 틀린 줄을 진짜 거절하는지 본다. 모르는 Layout 철자(`i64(_x,_y)`)는 `SW_BUILTIN_LAYOUT_KIND_i64` 가 없어 표가 컴파일되지 않는다.
        static_assert( Builtins::isValidTypeRow( { "bool", "bool", "none", "-", "Checkbox", "", "_", Builtins::Interp | Builtins::State, ReflectBuiltinLayout::None } ) == false,
                       "Interp needs num, f32 or angle" );
        static_assert( Builtins::isValidTypeRow( { "TagID", "sw::TagID", "none", "sw", "Packed", "", "_", Builtins::State, ReflectBuiltinLayout::None } ) == false,
                       "the Packed widget needs the packed text converter" );
        static_assert( Builtins::isValidContainerRow( { "map", "Map", Builtins::State, ContainerKind::Map } ) == false, "State needs a Sequence" );
        constexpr Builtins::ContainerRow kArrSplitWrapperRow[] = {
            {"vector", "Vector", Builtins::State, ContainerKind::Sequence},
            {"TArray", "Vector",  Builtins::None, ContainerKind::Sequence},
        };
        static_assert( Builtins::isOneShapePerWrapper( kArrSplitWrapperRow ) == false, "one wrapper has one shape" );
    } // namespace
} // namespace sw

namespace sw
{
    void ParserSession::loadReflectBuiltins()
    {
        TypeNameMap      typeNameMap;
        ContainerTypeMap containerTypeMap;
        typeNameMap.setStripPrefixes( _config._listTypeStripPrefix );

        for ( const Builtins::TypeRow& row : Builtins::kArrTypeRow )
        {
            BuiltinTypeTraits traits;
            traits._layout     = row._layout;
            traits._roles      = static_cast<ReflectBuiltinRole>( row._roles );
            traits._bPacked    = Builtins::isSame( row._pTextConv, Builtins::kTextConvPacked ) ? SW_TRUE : SW_FALSE;
            traits._listMember = Builtins::splitList( row._pLayoutMember );
            typeNameMap.registerEntry( row._pCanonical, string( Builtins::getNamespace( row ) ), Builtins::splitList( row._pAlias ) );
            typeNameMap.registerTraits( row._pCanonical, traits );
        }
        for ( const Builtins::ContainerRow& row : Builtins::kArrContainerRow )
        {
            ContainerTypeRule rule;
            rule._match  = row._pMatch;
            rule._type   = row._pWrapperStem;
            rule._kind   = row._kind;
            rule._bState = ( row._roles & Builtins::State ) != 0 ? SW_TRUE : SW_FALSE;
            rule._bFixed = ( row._roles & Builtins::Fixed ) != 0 ? SW_TRUE : SW_FALSE;
            containerTypeMap.registerRule( rule );
        }

        _typeNameMap      = std::move( typeNameMap );
        _containerTypeMap = std::move( containerTypeMap );
        SW_LOG_TRACE_ID( "ReflectBuiltinsLoader.TypesContainers", "types=%# containers=%#", static_cast<uint32>( SW_COUNT_OF( Builtins::kArrTypeRow ) ),
                         static_cast<uint32>( SW_COUNT_OF( Builtins::kArrContainerRow ) ) );
    }

    bool ParserSession::emitReflectBuiltinsGen( const AbsolutePath& outCppAbsPath, const string_view moduleName )
    {
        CodeEmitBuffer out;
        out.appendFormat( "%#\n// Source: %#\n\n", sw::config::kTextReflectionBanner, sw::config::kFileReflectBuiltins );
        out.append( "#include \"pch.h\"\n"
                    "#include \"Core/Base/Duration.h\"\n"
                    "#include \"Core/Math/Color.h\"\n"
                    "#include \"Core/Math/PackedValues.h\"\n"
                    "#include \"Core/String/Name/TagID.h\"\n"
                    "#include \"Core/Time/TimePoint.h\"\n"
                    "#include \"Engine/Object/HasSerializeState.h\"\n\n"
                    "namespace sw::generated\n"
                    "{\n" );
        for ( const Builtins::TypeRow& row : Builtins::kArrTypeRow )
        {
            const string_view                         canonical = row._pCanonical;
            StringBuilder<constant::buffer::kMax1024> aliasTable;
            for ( const string& alias : Builtins::makeRegistryAliases( row ) )
            {
                if ( alias == canonical )
                    continue;
                aliasTable.appendFormat( "%#\"%#\"", aliasTable.size() > 0 ? ", " : "\t\tstatic constexpr const ::utf8* kAliases[] = { ", alias );
            }
            const bool bAlias = aliasTable.size() > 0;
            if ( bAlias )
                aliasTable.append( " };\n" );

            out.appendFormat( "\t// --- %# ---\n\tstatic const ::sw::TypeDesc& getBuiltin_%#Desc()\n\t{\n%#", canonical, canonical, aliasTable.view() );
            out.appendFormat( "\t\tstatic constexpr ::sw::TypeDesc kType = ::sw::TypeDesc::makePrimitive( \"%#\", \"%#\", sizeof( %# ) )%#;\n\t\treturn kType;\n\t}\n", canonical, moduleName,
                              row._pCppType, bAlias ? ".withAliases( kAliases )" : "" );
            out.appendFormat( "\tstatic ::sw::TypeRegistrar s_Builtin_%#_registrar{ &getBuiltin_%#Desc };\n\n", canonical, canonical );
        }
        out.appendFormat( "\tvoid forceLinkBuiltinTypes();\n"
                          "\tvoid forceLinkBuiltinTypes()\n"
                          "\t{\n"
                          "\t\tvolatile const void* pAnchor = &s_Builtin_%#_registrar;\n"
                          "\t\t(void)pAnchor;\n"
                          "\t}\n"
                          "} // namespace sw::generated\n",
                          Builtins::kArrTypeRow[0]._pCanonical );

        if ( GeneratedFileUtil::writeIfChanged( outCppAbsPath, out.toString() ) == false )
            return false;
        SW_LOG_TRACE_ID( "ReflectBuiltinsLoader.EmittedTYPERegistrars", "Emitted %# TYPE registrars → %#", static_cast<uint32>( SW_COUNT_OF( Builtins::kArrTypeRow ) ), outCppAbsPath.str() );
        return true;
    }
} // namespace sw

#undef SW_BUILTIN_LAYOUT_MEMBERS_none
#undef SW_BUILTIN_LAYOUT_MEMBERS_num
#undef SW_BUILTIN_LAYOUT_MEMBERS_angle
#undef SW_BUILTIN_LAYOUT_MEMBERS_ticks
#undef SW_BUILTIN_LAYOUT_MEMBERS_f32
#undef SW_BUILTIN_LAYOUT_MEMBERS_i32
