#include "pch.h"

#include "Programs/ReflectionParser/Emit/LayoutSchemaGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Programs/ReflectionParser/Emit/CodeGenerator.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include <cmath>
#include <limits>

namespace sw
{
    LayoutSchemaGenerator::TypePlan::TypePlan() noexcept
        : _canonical{}
        , _reason{}
        , _full{}
        , _replicatedCanonical{}
        , _replicated{}
        , _unresolvedName{}
        , _unresolvedMember{}
        , _unresolvedLine{ 0 }
        , _bEligible{ SW_FALSE }
        , _bResolvedByParent{ SW_FALSE }
        , _bHasBase{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    LayoutSchemaGenerator::LayoutSchemaGenerator( const ParsedHeader& header, string sourceFilePath )
        : _header{ header }
        , _sourceFilePath{ std::move( sourceFilePath ) }
        , _listPlan{}
    {
    }

    namespace
    {
        /** @brief 범위 한쪽 끝입니다. 숫자면 `_value` 와 적힌 글이고, 필드 이름이면 그 필드가 사는 범위 깊이 · 타입 · 이름입니다. */
        struct LayoutSchemaBound
        {
            string  _text;                    ///< 적힌 글입니다(숫자면 C++ 리터럴로 그대로 낸다)
            string  _ownerFullyQualifiedName; ///< 필드 이름이면 그 필드를 가진 타입입니다
            string  _fieldName;               ///< 필드 이름이면 그 C++ 멤버 이름입니다
            float64 _value;
            uint32  _scopeDepth; ///< 필드 이름이면 그 범위 깊이입니다(0 이 최상위 타입)
            uint8   _bPresent;
            uint8   _bLiteral;
            uint8   _bNegate;

            LayoutSchemaBound() noexcept;
        };

        /** @brief 값 하나를 쓰는 자리입니다. 서술자 칸의 오프셋 · 값 타입 식 · 원소마다의 범위를 담습니다. */
        struct LayoutSchemaSite
        {
            const ParsedPropertyInfo* _pProp{ nullptr };
            string                    _ownerFullyQualifiedName; ///< 이 값을 멤버로 가진 타입입니다(비트필드 접근 함수가 씁니다). 원소면 비어 있습니다
            string                    _offsetExpr;              ///< 바로 위 묶음 기준 오프셋 식입니다(`offsetof( ::sw::Foo, _x )`, 원소는 `0`)
            string                    _typeExpr;                ///< 값의 C++ 타입 식입니다(`decltype( ::sw::Foo::_x )`, 원소는 `::sw::LayoutElementType< … >`)
            vector<LayoutSchemaBound> _listMin;                 ///< 하나면 모든 원소에, 수학 타입 원소 수만큼이면 원소마다 씁니다
            vector<LayoutSchemaBound> _listMax;
            uint8                     _bBitField{ SW_FALSE };
        };

        /** @brief 범위 이름을 찾는 범위 하나입니다. 타입과 볼 수 있는 필드 수(앞선 필드만)를 담습니다. 범위 깊이는 목록의 자리입니다. */
        struct LayoutSchemaScopeFrame
        {
            const ParsedTypeInfo* _pType;
            size_t                _limit;
        };

        /**
         * @brief 최상위 타입 하나의 스키마를 만드는 동안의 상태입니다. 서술자 칸(`LayoutSchemaGenerator::Tables::Node`)과 진단을 소유합니다.
         * @details 범위 풀기와 값 칸 방출(`emitProperties`)이 함께 씁니다. 둘 다 `LayoutSchemaGenerator.cpp` 에 있습니다.
         */
        struct LayoutSchemaEmitState
        {
            const ParsedHeader*            _pHeader;
            const string*                  _pSourcePath;
            const ParsedTypeInfo*          _pRoot;
            LayoutSchemaGenerator::Tables  _tables;
            vector<LayoutSchemaScopeFrame> _listScope;
            vector<string>                 _listInlineFullyQualifiedName;   ///< 지금 펼치는 중첩 타입들입니다(순환을 막습니다)
            vector<string>                 _listResolvedFullyQualifiedName; ///< 펼치며 바깥 범위 이름을 푼 중첩 타입입니다
            string                         _reason;
            string                         _unresolvedName;
            string                         _unresolvedMember;
            uint32                         _unresolvedLine;
            uint8                          _bError;

            LayoutSchemaEmitState( const ParsedHeader& header, const string& sourcePath, const ParsedTypeInfo& root );

            /**
             * @brief 타입의 프로퍼티를 선언 순서로 서술자 칸(`::sw::LayoutFieldDesc`)과 정규 문자열에 냅니다. 앞선 필드만 범위 이름으로 볼 수 있고, 펼친 중첩 타입이면 범위 깊이가 하나 늡니다.
             * @details 값의 종류(`ParsedPropertyInfo::LayoutType::ValueType`)마다 갈립니다. 표 · 등록 줄은 `LayoutSchemaGenerator` 가 짭니다.
             */
            void emitProperties( const ParsedTypeInfo& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode );
            /**
             * @brief 범위 이름을 안쪽 범위부터 바깥으로 찾습니다. 찾은 필드는 앞에 선언된 NoSave 아닌 정수 · 실수여야 합니다.
             * @param bIntegerSite 범위를 받는 값이 정수입니다. 그러면 범위 필드도 정수여야 합니다. 실수 필드를 정수로 바꾸면 소수부가 잘리기 때문입니다.
             * @param bDurationSite 범위를 받는 값이 시간 길이입니다. 시간 길이끼리만 범위가 된다(둘 다 int64 나노초라 그대로 견준다).
             */
            ReadResult resolveRangeName( const ParsedPropertyInfo& prop, const string& name, bool bIntegerSite, bool bDurationSite, LayoutSchemaBound& outBound );
            /**
             * @brief `Min` 또는 `Max` 글을 항마다 풉니다.
             * @return 생성 오류이거나 이름을 찾지 못했으면 false 입니다. 이름을 못 찾은 것은 `_unresolvedName` 에 남습니다.
             */
            [[nodiscard]] bool tryResolveBounds( const ParsedPropertyInfo& prop, const string& text, bool bInteger, bool bDuration, vector<LayoutSchemaBound>& outListBound );
            /** @brief 같은 헤더의 중첩 타입 @p nested 의 프로퍼티를 부모 스키마 안에 펼칩니다(`emitProperties`). 펼치는 동안 순환을 막는 목록에 올려 둔다. */
            void emitInlineProperties( const ParsedTypeInfo& nested, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode );
            void reportError( const ParsedPropertyInfo& prop, string_view message );
            /** @brief 첫 이유만 남깁니다. 타입이 적격이 아닌 까닭은 하나면 충분합니다. 오류와 달리 생성은 계속됩니다. */
            void markIneligible( const ParsedPropertyInfo& prop, string_view reason );
            /** @brief 의존을 더하고(같은 타입은 한 번) 그 번호를 돌려줍니다. 런타임 스키마의 의존 표 차례와 같습니다. */
            uint32 addDependency( const string& fieldName, const string& fullyQualifiedName );
            void   addEnum( const ParsedLayoutEnum& enumInfo );
        };

        struct LayoutSchemaGeneratorInternal
        {
            using ValueType = ParsedPropertyInfo::LayoutType::ValueType;

            /** @brief 값의 종류 하나의 성질과 코드젠입니다. */
            struct ValueTypeInfo
            {
                void ( *_emit )( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode ); ///< 정규 문자열과 서술자 칸을 낸다. nullptr 이면 인코딩 표 밖이다
                bool _bNumber;                                                                                                                                                                                                             ///< 수 하나다. `Min` · `Max` 를 받고 다른 필드의 범위 이름이 될 수 있다
                bool _bVariableLength;                                                                                                                                                                                                     ///< 길이가 실행 중에 정해진다. `MaxCount` 를 받는다
                bool _bContainer;                                                                                                                                                                                                          ///< 원소 타입(`LayoutType::_element`)이 있어야 한다
            };

            static const ValueTypeInfo& getValueTypeInfo( const ValueType type )
            {
                using Internal                 = LayoutSchemaGeneratorInternal;
                static constexpr auto kArrInfo = EnumArray<ValueType, ValueTypeInfo>::makeKeyed( {
                    { ValueType::Ineligible,                   { nullptr, false, false, false }},
                    {       ValueType::Bool,       { &Internal::emitBool, false, false, false }},
                    {    ValueType::Integer,     { &Internal::emitInteger, true, false, false }},
                    {    ValueType::Float32,     { &Internal::emitFloat32, true, false, false }},
                    {    ValueType::Float64,     { &Internal::emitFloat64, true, false, false }},
                    {       ValueType::Enum,       { &Internal::emitEnum, false, false, false }},
                    {     ValueType::String,      { &Internal::emitString, false, true, false }},
                    {       ValueType::Math,       { &Internal::emitMath, false, false, false }},
                    {     ValueType::Vector,       { &Internal::emitVector, false, true, true }},
                    {ValueType::StaticArray, { &Internal::emitStaticArray, false, false, true }},
                    {    ValueType::Reflect,    { &Internal::emitReflect, false, false, false }},
                    {     ValueType::Bitset,      { &Internal::emitBitset, false, true, false }},
                } );
                return kArrInfo[type];
            }

            static constexpr const utf8* kBaseFieldName = "(base)";

            /** @brief 칸 트리를 평평한 표 글로 폅니다. 묶음의 자식은 이어진 칸이고, 부모 칸 글 뒤에 첫 칸 번호(묶음이면 개수도)가 붙습니다. */
            static void flattenNodes( const vector<LayoutSchemaGenerator::Tables::Node>& listNode, vector<string>& outListEntry )
            {
                const size_t first = outListEntry.size();
                outListEntry.resize( first + listNode.size() );
                for ( size_t index = 0; index < listNode.size(); ++index )
                {
                    const LayoutSchemaGenerator::Tables::Node& node       = listNode[index];
                    const size_t                               childFirst = outListEntry.size();
                    StringBuilder<constant::buffer::kMax2048>  entry;
                    entry.append( node._call );
                    if ( node._childArgs == LayoutSchemaGenerator::Tables::Node::ChildArgs::Element )
                        entry.appendFormat( ", %#u", static_cast<int64>( childFirst ) );
                    else if ( node._childArgs == LayoutSchemaGenerator::Tables::Node::ChildArgs::Group )
                        entry.appendFormat( ", %#u, %#u", static_cast<int64>( childFirst ), static_cast<int64>( node._listChild.size() ) );
                    entry.append( " )" );
                    outListEntry[first + index] = entry.toString();
                    flattenNodes( node._listChild, outListEntry );
                }
            }

            /**
             * @brief 서술자 표 · 의존 표를 @p pTablePrefix 이름(`s_layoutProperties` · `s_arrLayoutDependency` 꼴)으로 쓰고, 스키마 생성자의 (표, 개수) · (의존 표, 개수) 인자 글을 돌려줍니다.
             * @param listEmittedEnum 이 등록 함수 안에서 이미 낸 열거자 값 표입니다(같은 이름을 두 번 정의하지 않는다).
             */
            static pair<string, string> emitTables( CodeEmit& emit, const LayoutSchemaGenerator::Tables& tables, const string& tablePrefix, vector<string>& listEmittedEnum )
            {
                const vector<LayoutSchemaGenerator::Tables::Node>& listRootNode   = tables._listRootNode;
                const vector<pair<string, string>>&                listDependency = tables._listDependency;
                // 플래그가 아닌 열거형의 등록 값(`Count` · 겹친 값 제외)입니다. 읽은 값이 이 안에 없으면 OutOfRange 입니다.
                for ( const ParsedLayoutEnum* pEnum : tables._listEnum )
                {
                    const string tableName = LayoutSchemaGeneratorInternal::makeEnumValueTableName( *pEnum );
                    if ( VectorUtil::addUnique( listEmittedEnum, tableName ) == false )
                        continue;
                    emit.linef( "static constexpr int64 %#[] =", tableName );
                    emit.line( "{" ).push();
                    for ( const ParsedEnumeratorInfo* pEnumerator : pEnum->collectDistinctValues() )
                    {
                        emit.linef( "static_cast<int64>( ::%#::%# ),", pEnum->_fullyQualifiedName, pEnumerator->_name );
                    }
                    emit.pop().line( "};" );
                }

                // 서술자 표입니다. 최상위 필드가 앞 칸들이고, 묶음의 자식은 그 뒤에 이어진 칸이다(`LayoutFieldDesc`).
                vector<string> listEntry;
                flattenNodes( listRootNode, listEntry );
                string fieldArgs = "nullptr, 0u";
                if ( listEntry.empty() == false )
                {
                    emit.linef( "static constexpr ::sw::LayoutFieldDesc %#Properties[] =", tablePrefix );
                    emit.line( "{" ).push();
                    for ( const string& entry : listEntry )
                    {
                        emit.linef( "%#,", entry );
                    }
                    emit.pop().line( "};" );
                    StringBuilder<constant::buffer::kMax128> args;
                    args.appendFormat( "%#Properties, %#u", tablePrefix, static_cast<int64>( listRootNode.size() ) );
                    fieldArgs = args.toString();
                }

                string dependencyArgs = "nullptr, 0u";
                if ( listDependency.empty() == false )
                {
                    emit.linef( "static const ::sw::LayoutSchema::Dependency %#Dependency[] =", tablePrefix );
                    emit.line( "{" ).push();
                    for ( const pair<string, string>& dependency : listDependency )
                    {
                        emit.linef( "{ %#, %# },", CodeEmit::quoted( dependency.first ), CodeEmit::quoted( dependency.second ) );
                    }
                    emit.pop().line( "};" );
                    StringBuilder<constant::buffer::kMax128> args;
                    args.appendFormat( "%#Dependency, %#u", tablePrefix, static_cast<int64>( listDependency.size() ) );
                    dependencyArgs = args.toString();
                }
                return { fieldArgs, dependencyArgs };
            }

            /** @brief 원소 @p elementIndex 의 범위입니다. 항이 하나면 모든 원소가 같습니다. */
            static const LayoutSchemaBound& pickBound( const vector<LayoutSchemaBound>& listBound, const size_t elementIndex )
            {
                return listBound.size() == 1 ? listBound.front() : listBound[elementIndex];
            }

            static string makeFieldBound( const LayoutSchemaBound& bound )
            {
                StringBuilder<constant::buffer::kMax1024> text;
                text.appendFormat( "::sw::LayoutFieldDesc::Bound::field( %#u, offsetof( ::%#, %# ), ::sw::LayoutFieldDesc::getLayoutScalarType< decltype( ::%#::%# ) >(), %# )", bound._scopeDepth, bound._ownerFullyQualifiedName,
                                   bound._fieldName, bound._ownerFullyQualifiedName, bound._fieldName, bound._bNegate == SW_TRUE ? "true" : "false" );
                return text.toString();
            }

            /** @brief 정수 자리의 `::sw::LayoutFieldDesc::Bound` 식입니다. */
            static string makeIntegerBound( const LayoutSchemaBound& bound )
            {
                if ( bound._bPresent == SW_FALSE )
                    return "::sw::LayoutFieldDesc::Bound::none()";
                if ( bound._bLiteral == SW_FALSE )
                    return makeFieldBound( bound );
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "::sw::LayoutFieldDesc::Bound::integer( %# )", static_cast<int64>( bound._value ) );
                return text.toString();
            }

            /** @brief 실수 자리의 `::sw::LayoutFieldDesc::Bound` 식입니다. @p bFloat32 면 `Step` 자리라 숫자를 float32 로 바꿉니다. */
            static string makeFloatBound( const LayoutSchemaBound& bound, const bool bFloat32 )
            {
                if ( bound._bPresent == SW_FALSE )
                    return "::sw::LayoutFieldDesc::Bound::none()";
                if ( bound._bLiteral == SW_FALSE )
                    return makeFieldBound( bound );
                // 숫자는 적힌 글을 C++ 리터럴로 그대로 내 컴파일러가 값을 정한다. `Step` 자리는 float32 로 바꾼 값이고, 넓혀 실어도 되돌리면 같다.
                StringBuilder<constant::buffer::kMax256> text;
                if ( bFloat32 )
                    text.appendFormat( "::sw::LayoutFieldDesc::Bound::real( static_cast<float64>( static_cast<float32>( %# ) ) )", bound._text );
                else
                    text.appendFormat( "::sw::LayoutFieldDesc::Bound::real( static_cast<float64>( %# ) )", bound._text );
                return text.toString();
            }

            /** @brief 가변 길이 단계 수입니다(vector · 문자열). 중첩 REFLECT 타입 안은 그 타입의 키가 맡으므로 세지 않습니다. */
            static int32 countVariableLengthLevels( const ParsedPropertyInfo::LayoutType& type )
            {
                int32 count = getValueTypeInfo( type._type )._bVariableLength ? 1 : 0;
                if ( type._element != nullptr )
                    count += countVariableLengthLevels( *type._element );
                return count;
            }

            /** @brief 원소 타입까지 내려가 인코딩 표 밖의 것을 찾습니다. 없으면 빈 문자열입니다. */
            static string findIneligibleReason( const ParsedPropertyInfo::LayoutType& type )
            {
                const ValueTypeInfo& info = getValueTypeInfo( type._type );
                if ( info._emit == nullptr )
                    return type._reason;
                if ( type._element != nullptr )
                    return findIneligibleReason( *type._element );
                if ( info._bContainer )
                    return "container element type is unknown";
                return {};
            }

            static void appendEnumCanonical( LayoutCanonicalBuilder& outValue, const ParsedLayoutEnum& enumInfo )
            {
                outValue.appendFormat( "enum{%#;%#;", enumInfo._fullyQualifiedName, enumInfo._underlyingTypeName );
                outValue.append( enumInfo._bIsBitFlag == SW_TRUE ? "flags" : "plain" );
                if ( enumInfo._countEnumerator.empty() == false )
                    outValue.appendFormat( ";count=%#", enumInfo._countEnumerator );
                for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
                {
                    outValue.appendFormat( ";%#=%#", enumerator._name, static_cast<int64>( enumerator._value ) );
                }
                outValue.append( '}' );
            }

            static void appendFieldHead( LayoutCanonicalBuilder& outValue, const ParsedPropertyInfo& prop )
            {
                outValue.appendFormat( "F=%#:%#", prop._memberName, prop._typeName );
                if ( prop._bIsBitField == SW_TRUE )
                    outValue.append( ":bit" );
                if ( prop._minRangeExpr._text.empty() == false )
                    outValue.appendFormat( ":min=%#", prop._minRangeExpr._text );
                if ( prop._maxRangeExpr._text.empty() == false )
                    outValue.appendFormat( ":max=%#", prop._maxRangeExpr._text );
                if ( prop._bHasStep == SW_TRUE )
                    outValue.appendFormat( ":step=%#", CodeEmit::floatText( static_cast<float64>( prop._step ) ) );
                if ( prop._bHasMaxCount == SW_TRUE )
                    outValue.appendFormat( ":maxcount=%#", static_cast<int64>( prop._maxCount ) );
                outValue.append( ':' );
            }

            static LayoutSchemaGenerator::Tables::Node makeInteger( const LayoutSchemaSite& site, const LayoutSchemaBound& minBound, const LayoutSchemaBound& maxBound )
            {
                StringBuilder<constant::buffer::kMax2048> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeInteger( %#, ::sw::LayoutFieldDesc::getLayoutScalarType< %# >(), %#, %#", site._offsetExpr, site._typeExpr,
                                   makeIntegerBound( minBound ), makeIntegerBound( maxBound ) );
                return LayoutSchemaGenerator::Tables::Node( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static LayoutSchemaGenerator::Tables::Node makeFloat( const LayoutSchemaSite& site, const ValueType type, const LayoutSchemaBound& minBound, const LayoutSchemaBound& maxBound )
            {
                const ParsedPropertyInfo&                 prop = *site._pProp;
                StringBuilder<constant::buffer::kMax2048> call;
                if ( prop._bHasStep == SW_TRUE )
                {
                    // `Step` 은 float32 · float32 수학 타입만 받는다(아니면 `emitProperty` 가 생성 오류로 멈춘다). 간격은 %.9g 라 float32 로 되돌려도 같은 값이다.
                    call.appendFormat( "::sw::LayoutFieldDesc::makeFloat32( %#, %#, %#, static_cast<float32>( %# )", site._offsetExpr, makeFloatBound( minBound, true ),
                                       makeFloatBound( maxBound, true ), CodeEmit::floatText( static_cast<float64>( prop._step ) ) );
                }
                else if ( type == ValueType::Float32 )
                {
                    call.appendFormat( "::sw::LayoutFieldDesc::makeFloat32( %#, %#, %#, 0.0f", site._offsetExpr, makeFloatBound( minBound, false ),
                                       makeFloatBound( maxBound, false ) );
                }
                else
                {
                    call.appendFormat( "::sw::LayoutFieldDesc::makeFloat64( %#, %#, %#", site._offsetExpr, makeFloatBound( minBound, false ),
                                       makeFloatBound( maxBound, false ) );
                }
                return LayoutSchemaGenerator::Tables::Node( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static LayoutSchemaGenerator::Tables::Node makeBool( const LayoutSchemaSite& site )
            {
                StringBuilder<constant::buffer::kMax2048> call;
                if ( site._bBitField == SW_TRUE )
                {
                    // 비트필드는 주소가 없다. 바로 위 객체를 받는 접근 함수 둘을 낸다(언리얼 `FBoolProperty` 의 생성 SetBit 자리). 1 비트라 값 비교와 쓰는 비트가 같다.
                    const string& owner  = site._ownerFullyQualifiedName;
                    const string& member = site._pProp->_memberName;
                    call.appendFormat( "::sw::LayoutFieldDesc::makeBitFieldBool( []( const void* pOwner ) -> bool { return static_cast<const ::%#*>( pOwner )->%# != 0; }, "
                                       "[]( void* pOwner, const bool bValue ) { ::%#& owner = *static_cast< ::%#* >( pOwner ); owner.%# = static_cast<decltype( owner.%# )>( bValue ? 1 : 0 ); }",
                                       owner, member, owner, owner, member, member );
                }
                else
                {
                    call.appendFormat( "::sw::LayoutFieldDesc::makeBool( %#", site._offsetExpr );
                }
                return LayoutSchemaGenerator::Tables::Node( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static void emitEnum( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                const ParsedLayoutEnum& enumInfo = *type._enum;
                appendEnumCanonical( outCanonical, enumInfo );
                StringBuilder<constant::buffer::kMax256> enumTypeText;
                enumTypeText.appendFormat( "::%#", enumInfo._fullyQualifiedName );
                const string_view                         enumType = enumTypeText.view();
                StringBuilder<constant::buffer::kMax8192> call;
                if ( enumInfo._bIsBitFlag == SW_TRUE )
                {
                    // 비트 플래그는 켜진 비트의 조합이라 범위가 없다. 기반 타입 폭으로 쓰고, 등록된 비트(모든 열거자의 합) 밖은 해석기가 거절한다.
                    StringBuilder<constant::buffer::kMax4096> mask;
                    for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
                    {
                        if ( mask.size() > 0 )
                            mask.append( " | " );
                        mask.appendFormat( "static_cast<uint64>( %#::%# )", enumType, enumerator._name );
                    }
                    call.appendFormat( "::sw::LayoutFieldDesc::makeFlagEnum( %#, ::sw::LayoutFieldDesc::getLayoutScalarType< %# >(), %#", site._offsetExpr, enumType,
                                       mask.size() > 0 ? mask.view() : string_view( "0" ) );
                    outListNode.emplace_back( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
                    return;
                }

                // 범위는 [가장 작은 열거자, Count - 1] 이고, `Count` 가 없으면 [가장 작은 열거자, 가장 큰 열거자] 입니다. 기반 타입 전체 폭으로
                // 쓰지 않습니다 — 열거자 셋에 8 비트를 쓰고, 그 폭은 선언에 `Count` 를 적었는지라는 우연으로 갈립니다(언리얼도 열거형 프로퍼티를
                // 가장 큰 열거자 값의 비트 수로 복제합니다). 어느 열거자가 끝인지는 파서의 값으로 고르고 값은 컴파일러가 계산합니다.
                const vector<const ParsedEnumeratorInfo*> listValue = enumInfo.collectDistinctValues();
                const ParsedEnumeratorInfo*               pMin      = nullptr;
                const ParsedEnumeratorInfo*               pMax      = nullptr;
                for ( const ParsedEnumeratorInfo* pEnumerator : listValue )
                {
                    if ( pMin == nullptr || pEnumerator->_value < pMin->_value )
                        pMin = pEnumerator;
                    if ( pMax == nullptr || pEnumerator->_value > pMax->_value )
                        pMax = pEnumerator;
                }
                if ( pMin == nullptr || pMax == nullptr )
                {
                    // 열거자가 없거나 `Count` 뿐인 열거형은 범위의 끝이 없다.
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "enum '%#' has no enumerators besides its count to bound the range", enumInfo._fullyQualifiedName );
                    state.reportError( *site._pProp, message.view() );
                    return;
                }
                const uint64 width = static_cast<uint64>( pMax->_value ) - static_cast<uint64>( pMin->_value );
                if ( width > static_cast<uint64>( std::numeric_limits<uint32>::max() ) )
                {
                    // 범위 비트는 32 비트까지입니다. 넘는 열거형을 실행 중 쓰기 실패로 두지 않고 생성에서 멈춥니다.
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "enum '%#' spans more than 32 bits of values", enumInfo._fullyQualifiedName );
                    state.reportError( *site._pProp, message.view() );
                    return;
                }
                state.addEnum( enumInfo );
                const uint32                             valueCount = static_cast<uint32>( listValue.size() );
                StringBuilder<constant::buffer::kMax512> maxExpr;
                if ( enumInfo._countEnumerator.empty() )
                    maxExpr.appendFormat( "static_cast<int64>( %#::%# )", enumType, pMax->_name );
                else
                    maxExpr.appendFormat( "static_cast<int64>( %#::%# ) - 1", enumType, enumInfo._countEnumerator );
                call.appendFormat( "::sw::LayoutFieldDesc::makeEnum( %#, ::sw::LayoutFieldDesc::getLayoutScalarType< %# >(), static_cast<int64>( %#::%# ), %#, %#, %#u", site._offsetExpr, enumType, enumType,
                                   pMin->_name, maxExpr.view(), LayoutSchemaGeneratorInternal::makeEnumValueTableName( enumInfo ), valueCount );
                outListNode.emplace_back( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static LayoutSchemaSite makeElementSite( const LayoutSchemaSite& parent )
            {
                LayoutSchemaSite child = parent;
                child._ownerFullyQualifiedName.clear();
                child._offsetExpr = "0";
                StringBuilder<constant::buffer::kMax1024> typeExpr;
                typeExpr.appendFormat( "::sw::LayoutElementType< %# >", parent._typeExpr );
                child._typeExpr  = typeExpr.toString();
                child._bBitField = SW_FALSE;
                return child;
            }

            static void emitVector( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                StringBuilder<constant::buffer::kMax2048> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeVector( %#, %#u, &::sw::LayoutVectorOpsOf< %# >::kInstance", site._offsetExpr, site._pProp->_maxCount, site._typeExpr );
                emitContainer( state, site, type, call.view(), "vec<", outCanonical, outListNode );
            }

            static void emitStaticArray( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                StringBuilder<constant::buffer::kMax2048> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeStaticArray( %#, &::sw::LayoutArrayOpsOf< %# >::kInstance", site._offsetExpr, site._typeExpr );
                emitContainer( state, site, type, call.view(), "arr<", outCanonical, outListNode );
            }

            static void emitContainer( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, const string_view call, const string_view canonicalHead, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                LayoutSchemaGenerator::Tables::Node node( string( call ), LayoutSchemaGenerator::Tables::Node::ChildArgs::Element );
                outCanonical.append( canonicalHead );
                emitValue( state, makeElementSite( site ), *type._element, outCanonical, node._listChild );
                outCanonical.append( '>' );
                outListNode.push_back( std::move( node ) );
            }

            static const ParsedTypeInfo* findHeaderType( const LayoutSchemaEmitState& state, const string& fullyQualifiedName )
            {
                return VectorUtil::findBy<&ParsedTypeInfo::_fullyQualifiedName>( state._pHeader->_listType, fullyQualifiedName );
            }

            /** @brief 같은 헤더의 중첩 타입을 부모 스키마 안에 펼칠 수 있는지 봅니다. 기반과 읽기 검사가 없고 스키마 필드가 모두 공개여야 합니다. */
            static bool canInline( const LayoutSchemaEmitState& state, const ParsedTypeInfo* pNested )
            {
                if ( pNested == nullptr )
                    return false;
                const bool bHasExtraLogic = pNested->_baseCount != 0 || pNested->_readValidate.empty() == false;
                if ( bHasExtraLogic )
                    return false;
                if ( VectorUtil::contains( state._listInlineFullyQualifiedName, pNested->_fullyQualifiedName ) )
                    return false;
                const bool bHasPrivateField = ContainerUtil::containsIf( pNested->_listProperty, []( const ParsedPropertyInfo& prop )
                { return prop._bNoSave == SW_FALSE && prop._bPublic == SW_FALSE; } );
                return bHasPrivateField == false;
            }

            static void emitReflect( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                const string&         fullyQualifiedName = type._fullyQualifiedName;
                const ParsedTypeInfo* pNested            = findHeaderType( state, fullyQualifiedName );
                if ( canInline( state, pNested ) )
                {
                    StringBuilder<constant::buffer::kMax512> call;
                    call.appendFormat( "::sw::LayoutFieldDesc::makeInline( %#", site._offsetExpr );
                    LayoutSchemaGenerator::Tables::Node node( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::Group );
                    outCanonical.appendFormat( "inline{T=%#|", fullyQualifiedName );
                    state.emitInlineProperties( *pNested, outCanonical, node._listChild );
                    outCanonical.append( '}' );
                    outListNode.push_back( std::move( node ) );
                    return;
                }

                outCanonical.appendFormat( "ref{%#}", fullyQualifiedName );
                const bool                               bSelf = fullyQualifiedName == state._pRoot->_fullyQualifiedName;
                StringBuilder<constant::buffer::kMax512> call;
                if ( bSelf )
                    call.appendFormat( "::sw::LayoutFieldDesc::makeDependency( %#, ::sw::LayoutFieldDesc::kSelfDependency", site._offsetExpr );
                else
                    call.appendFormat( "::sw::LayoutFieldDesc::makeDependency( %#, %#u", site._offsetExpr, state.addDependency( site._pProp->_memberName, fullyQualifiedName ) );
                outListNode.emplace_back( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static void emitBool( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "bool" );
                outListNode.push_back( makeBool( site ) );
            }

            static void emitInteger( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "int" );
                outListNode.push_back( makeInteger( site, pickBound( site._listMin, 0 ), pickBound( site._listMax, 0 ) ) );
            }

            static void emitFloat32( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "f32" );
                outListNode.push_back( makeFloat( site, ValueType::Float32, pickBound( site._listMin, 0 ), pickBound( site._listMax, 0 ) ) );
            }

            static void emitFloat64( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "f64" );
                outListNode.push_back( makeFloat( site, ValueType::Float64, pickBound( site._listMin, 0 ), pickBound( site._listMax, 0 ) ) );
            }

            static void emitMath( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                const vector<string>& listMember = type._listMathMember;
                outCanonical.appendFormat( "math(%#)", type._typeName );
                StringBuilder<constant::buffer::kMax512> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeMath( %#", site._offsetExpr );
                LayoutSchemaGenerator::Tables::Node node( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::Group );
                for ( size_t memberIndex = 0; memberIndex < listMember.size(); ++memberIndex )
                {
                    LayoutSchemaSite                         child = makeElementSite( site );
                    StringBuilder<constant::buffer::kMax256> expr;
                    expr.appendFormat( "offsetof( ::sw::%#, %# )", type._typeName, listMember[memberIndex] );
                    child._offsetExpr = expr.toString();
                    expr.clear();
                    expr.appendFormat( "decltype( ::sw::%#::%# )", type._typeName, listMember[memberIndex] );
                    child._typeExpr                   = expr.toString();
                    const LayoutSchemaBound& minBound = pickBound( site._listMin, memberIndex );
                    const LayoutSchemaBound& maxBound = pickBound( site._listMax, memberIndex );
                    if ( type._bIntegerMath == SW_TRUE )
                        node._listChild.push_back( makeInteger( child, minBound, maxBound ) );
                    else
                        node._listChild.push_back( makeFloat( child, ValueType::Float32, minBound, maxBound ) );
                }
                outListNode.push_back( std::move( node ) );
            }

            static void emitString( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "str" );
                StringBuilder<constant::buffer::kMax512> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeString( %#, %#u", site._offsetExpr, site._pProp->_maxCount );
                outListNode.emplace_back( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static void emitBitset( LayoutSchemaEmitState&, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType&, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                outCanonical.append( "bits" );
                StringBuilder<constant::buffer::kMax512> call;
                call.appendFormat( "::sw::LayoutFieldDesc::makeBitset( %#, %#u", site._offsetExpr, site._pProp->_maxCount );
                outListNode.emplace_back( call.toString(), LayoutSchemaGenerator::Tables::Node::ChildArgs::None );
            }

            static void emitValue( LayoutSchemaEmitState& state, const LayoutSchemaSite& site, const ParsedPropertyInfo::LayoutType& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                const ValueTypeInfo& info = getValueTypeInfo( type._type );
                if ( info._emit != nullptr )
                    info._emit( state, site, type, outCanonical, outListNode );
            }

            /**
             * @brief 프로퍼티 하나의 키를 검사하고 칸을 냅니다. 적격이 아니면 이유만 남기고 칸을 내지 않습니다.
             * @details 키를 잘못 적은 것은 타입이 적격이든 아니든 생성 오류입니다. 고칠 곳이 선언에 있기 때문입니다.
             */
            static void emitProperty( LayoutSchemaEmitState& state, const ParsedTypeInfo& owner, const ParsedPropertyInfo& prop, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
            {
                if ( prop._bNoSave == SW_TRUE )
                    return;
                if ( prop._layoutType == nullptr )
                {
                    state.markIneligible( prop, "field type was not classified" );
                    return;
                }
                const ParsedPropertyInfo::LayoutType& type          = *prop._layoutType;
                const ParsedPropertyInfo::LayoutType& leaf          = type.getLeaf();
                const ValueType                       componentType = leaf.getComponentType();
                const int32                           variable      = countVariableLengthLevels( type );
                const bool                            bNumeric      = getValueTypeInfo( componentType )._bNumber;
                const bool                            bHasRange     = prop._minRangeExpr._text.empty() == false || prop._maxRangeExpr._text.empty() == false;
                const size_t                          elementCount  = leaf._listMathMember.empty() ? 1 : leaf._listMathMember.size();

                // 1) 키 검사. 생성 오류입니다
                const bool bRangeOnNonNumeric = bHasRange && bNumeric == false && componentType != ValueType::Ineligible;
                if ( bRangeOnNonNumeric )
                    state.reportError( prop, "Min/Max apply to integer, floating-point and math fields only" );
                if ( prop._bHasStep == SW_TRUE )
                {
                    if ( componentType != ValueType::Float32 )
                        state.reportError( prop, "Step applies to float32 fields (and float32 math types) only" );
                    else if ( ( prop._step > 0.0f ) == false )
                        state.reportError( prop, "Step must be greater than zero" );
                    else if ( prop._minRangeExpr._text.empty() || prop._maxRangeExpr._text.empty() )
                        state.reportError( prop, "Step needs both Min and Max" );
                }
                if ( prop._bHasMaxCount == SW_TRUE && variable == 0 )
                    state.reportError( prop, "MaxCount applies to string, vector and DynamicBitset fields only" );

                LayoutSchemaSite                         site;
                StringBuilder<constant::buffer::kMax512> expr;
                site._pProp                   = &prop;
                site._ownerFullyQualifiedName = owner._fullyQualifiedName;
                expr.appendFormat( "offsetof( ::%#, %# )", owner._fullyQualifiedName, prop._memberName );
                site._offsetExpr = expr.toString();
                expr.clear();
                expr.appendFormat( "decltype( ::%#::%# )", owner._fullyQualifiedName, prop._memberName );
                site._typeExpr  = expr.toString();
                site._bBitField = prop._bIsBitField;
                site._listMin.emplace_back();
                site._listMax.emplace_back();
                if ( bNumeric )
                {
                    // 시간 길이의 경계는 `Units` 의 단위로 센 수라 소수(0.5 ms)도 받는다 — 아래에서 정수 나노초로 바꾼다.
                    const bool bDuration = leaf._bDuration == SW_TRUE;
                    const bool bInteger  = componentType == ValueType::Integer && bDuration == false;
                    if ( state.tryResolveBounds( prop, prop._minRangeExpr._text, bInteger, bDuration, site._listMin ) == false ||
                         state.tryResolveBounds( prop, prop._maxRangeExpr._text, bInteger, bDuration, site._listMax ) == false )
                        return;
                    const bool bMinCountMismatch = site._listMin.size() != 1 && site._listMin.size() != elementCount;
                    const bool bMaxCountMismatch = site._listMax.size() != 1 && site._listMax.size() != elementCount;
                    if ( bMinCountMismatch || bMaxCountMismatch )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message, "Min/Max list has %#/%# terms but the value has %# elements", static_cast<int64>( site._listMin.size() ),
                                      static_cast<int64>( site._listMax.size() ), static_cast<int64>( elementCount ) );
                        state.reportError( prop, message.view() );
                        return;
                    }
                    // 각의 숫자 경계는 도로 적혀 있고 메모리는 라디안이다 — 데이터 글 `180` 이 담기는 것과 같은 식으로 바꿔야 경계 값이 경계 안에 든다.
                    // 시간 길이의 숫자 경계는 단위로 센 수라 정수 나노초로 바꾼다. 필드 이름 경계는 같은 칸(라디안 · 나노초 틱)을 읽으므로 그대로다.
                    const bool bAngle = leaf._bAngle == SW_TRUE;
                    for ( vector<LayoutSchemaBound>* pListBound : { &site._listMin, &site._listMax } )
                    {
                        for ( LayoutSchemaBound& bound : *pListBound )
                        {
                            if ( bound._bPresent == SW_FALSE || bound._bLiteral == SW_FALSE )
                                continue;
                            if ( bAngle )
                            {
                                StringBuilder<constant::buffer::kMax256> radians;
                                radians.appendFormat( "::sw::Radians::fromDegrees( static_cast<float32>( %# ) ).radians()", bound._text );
                                bound._text = radians.toString();
                            }
                            if ( bDuration == false )
                                continue;
                            Duration nanoseconds;
                            if ( Duration::fromKeyUnit( bound._value, prop.getDurationUnitNanoseconds(), nanoseconds ) == false )
                            {
                                state.reportError( prop, "시간 길이 칸의 Min/Max 수가 PROPERTY( Units = … ) 의 시간 단위로 int64 나노초에 들지 않는다" );
                                return;
                            }
                            bound._value = static_cast<float64>( nanoseconds.toNanoseconds() ); // makeIntegerBound 가 int64 로 낸다
                        }
                    }
                }

                // 압축 타입(half · unorm · snorm · OctahedralNormal · RGB10A2)은 인코딩 표에 없다. 포인터처럼 적격이 아닌 것과 달리 저장용으로 만든 타입이라
                // 스키마 없이 등록되면 넷 · 롤백에서야 드러나므로 여기서 멈춘다. 스키마에 실으려면 Layout 칸(`ReflectBuiltins.xxx`)이 성분 규칙을 갖거나 새 인코딩 종류를 더한다.
                if ( leaf._bPacked == SW_TRUE )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "packed type '%#' is not in the layout encoding table - mark the field NoSave or add a packed encoding to the generator", leaf._typeName );
                    state.reportError( prop, message.view() );
                    return;
                }

                // 2) 적격 판정. 오류가 아닙니다
                const string reason = findIneligibleReason( type );
                if ( reason.empty() == false )
                {
                    state.markIneligible( prop, reason );
                    return;
                }
                if ( variable > 1 )
                {
                    state.markIneligible( prop, "nested variable-length values (vector of vector or string) need a MaxCount each" );
                    return;
                }
                if ( variable == 1 && prop._bHasMaxCount == SW_FALSE )
                {
                    state.markIneligible( prop, "variable-length value without MaxCount" );
                    return;
                }
                if ( componentType == ValueType::Enum && leaf._enum->collectDistinctValues().empty() )
                {
                    state.markIneligible( prop, "enum has no enumerators" );
                    return;
                }

                appendFieldHead( outCanonical, prop );
                emitValue( state, site, type, outCanonical, outListNode );
                outCanonical.append( '|' );
            }

            /** @brief 플래그가 아닌 열거형의 등록 값 표 이름입니다(`static constexpr int64 …[]`). */
            static string makeEnumValueTableName( const ParsedLayoutEnum& enumInfo )
            {
                StringBuilder<constant::buffer::kMax256> b;
                b.appendFormat( "s_arrLayoutEnum_%#", CodeGenerator::sanitizeIdentifier( enumInfo._fullyQualifiedName ) );
                return b.toString();
            }
        };
    } // namespace

    bool LayoutSchemaGenerator::makePlan()
    {
        _listPlan.clear();
        _listPlan.resize( _header._listType.size() );

        bool           bValid = true;
        vector<string> listResolvedFullyQualifiedName;
        for ( size_t typeIndex = 0; typeIndex < _header._listType.size(); ++typeIndex )
        {
            const ParsedTypeInfo& type = _header._listType[typeIndex];
            TypePlan&             plan = _listPlan[typeIndex];
            if ( type._bValue == SW_TRUE )
            {
                plan._reason = "REFLECT( Value ) type is carried as one value, not as fields";
                continue;
            }
            LayoutSchemaEmitState state( _header, _sourceFilePath, type );

            LayoutCanonicalBuilder canonical;
            canonical.appendFormat( "T=%#|", type._fullyQualifiedName );
            const bool bHasBase = type._baseCount == 1 && type._bParentReflected == SW_TRUE && type._parentFullyQualifiedName.empty() == false;
            if ( bHasBase )
            {
                canonical.appendFormat( "B=%#|", type._parentFullyQualifiedName );
                (void)state.addDependency( LayoutSchemaGeneratorInternal::kBaseFieldName, type._parentFullyQualifiedName ); // 기반은 의존 0 번이다(런타임 `LayoutSchema::_pBaseCast`)
            }
            state._listInlineFullyQualifiedName.push_back( type._fullyQualifiedName );
            state.emitProperties( type, canonical, state._tables._listRootNode );

            if ( state._bError == SW_TRUE )
                bValid = false;
            if ( planReplicated( type, plan ) == false )
                bValid = false;
            listResolvedFullyQualifiedName.insert( listResolvedFullyQualifiedName.end(), state._listResolvedFullyQualifiedName.begin(), state._listResolvedFullyQualifiedName.end() );
            plan._unresolvedName   = state._unresolvedName;
            plan._unresolvedMember = state._unresolvedMember;
            plan._unresolvedLine   = state._unresolvedLine;
            if ( state._reason.empty() == false )
            {
                plan._reason = state._reason;
                continue;
            }
            plan._bEligible = SW_TRUE;
            plan._bHasBase  = bHasBase ? SW_TRUE : SW_FALSE;
            plan._canonical = canonical.toString();
            plan._full      = std::move( state._tables );
        }

        // 바깥 타입의 필드를 범위로 쓰는 타입은 같은 헤더의 부모가 펼치며 그 이름을 풀어야 합니다. 아무도 풀지 않았으면 선언이 틀렸습니다.
        for ( size_t typeIndex = 0; typeIndex < _listPlan.size(); ++typeIndex )
        {
            TypePlan&             plan = _listPlan[typeIndex];
            const ParsedTypeInfo& type = _header._listType[typeIndex];
            if ( plan._unresolvedName.empty() )
                continue;
            if ( VectorUtil::contains( listResolvedFullyQualifiedName, type._fullyQualifiedName ) )
            {
                plan._bResolvedByParent = SW_TRUE;
                continue;
            }
            SW_PARSER_LOG_ERROR_AT( "LayoutSchemaGenerator.ERRORLayoutSchemaRange", ParsedHeader::makeSourceSite( _sourceFilePath, plan._unresolvedLine ),
                                    "layout schema of '%#::%#': range name '%#' is not a field of this type, and no type in this header "
                                    "embeds it with such a field declared before it",
                                    type._fullyQualifiedName, plan._unresolvedMember, plan._unresolvedName );
            bValid = false;
        }
        return bValid;
    }

    bool LayoutSchemaGenerator::planReplicated( const ParsedTypeInfo& type, TypePlan& outPlan ) const
    {
        // `Replicated` 칸만 남긴 사본을 같은 값 방출기로 돈다 — 칸 표는 하나의 인코딩 규칙이고, 범위 이름은 사본 안(앞선 Replicated 칸)에서만 풀린다.
        // 사본은 이름과 그 칸만 든다 — 값 방출기가 타입에서 읽는 것이 둘뿐이고, 타입 전체(메서드 · 이벤트 · 칸 전부) 복사는 Replicated 가 없는 대부분의 타입에서 낭비다.
        ParsedTypeInfo replicatedType;
        replicatedType._fullyQualifiedName = type._fullyQualifiedName;
        for ( const ParsedPropertyInfo& prop : type._listProperty )
        {
            if ( prop._bReplicated == SW_FALSE )
                continue;
            if ( prop._bNoSave == SW_TRUE )
            {
                SW_PARSER_LOG_ERROR_AT( "LayoutSchemaGenerator.ERRORReplicatedTransient", ParsedHeader::makeSourceSite( _sourceFilePath, prop._line ),
                                        "replicated schema of '%#::%#': a Replicated field cannot be NoSave", type._fullyQualifiedName, prop._memberName );
                return false;
            }
            replicatedType._listProperty.push_back( prop );
        }
        if ( replicatedType._listProperty.empty() )
            return true;

        LayoutSchemaEmitState  state( _header, _sourceFilePath, replicatedType );
        LayoutCanonicalBuilder canonical;
        canonical.appendFormat( "R=%#|", type._fullyQualifiedName );
        state._listInlineFullyQualifiedName.push_back( type._fullyQualifiedName );
        state.emitProperties( replicatedType, canonical, state._tables._listRootNode );
        if ( state._bError == SW_TRUE )
            return false;
        if ( state._reason.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "LayoutSchemaGenerator.ERRORReplicatedUnencodable", type._site,
                                    "replicated schema of '%#': Replicated field is not in the layout encoding table - %#", type._fullyQualifiedName, state._reason );
            return false;
        }
        if ( state._unresolvedName.empty() == false )
        {
            SW_PARSER_LOG_ERROR_AT( "LayoutSchemaGenerator.ERRORReplicatedRange", ParsedHeader::makeSourceSite( _sourceFilePath, state._unresolvedLine ),
                                    "replicated schema of '%#::%#': range name '%#' must be a Replicated field declared before it", type._fullyQualifiedName,
                                    state._unresolvedMember, state._unresolvedName );
            return false;
        }
        outPlan._replicatedCanonical = canonical.toString();
        outPlan._replicated          = std::move( state._tables );
        return true;
    }

    void LayoutSchemaGenerator::emitRegistration( CodeEmit& emit, const size_t typeIndex ) const
    {
        const TypePlan& plan = _listPlan[typeIndex];
        vector<string>  listEmittedEnum;

        // 복제 스키마 — `Replicated` 칸만 든 두 번째 표다. 기반 · 검증은 없다(기반의 복제 칸은 `ReplicatedLayout` 이 거절한다, 검증은 타입 전체의 것이다).
        // 스키마가 생성자 인자로 이것을 가리키므로 먼저 낸다(둘 다 상수 초기화된다 — 의존 표가 있는 타입만 그 표가 첫 호출에 지어진다).
        const utf8* pReplicated = "nullptr";
        if ( plan._replicatedCanonical.empty() == false )
        {
            const pair<string, string> tableArgs = LayoutSchemaGeneratorInternal::emitTables( emit, plan._replicated, "s_arrReplicated", listEmittedEnum );
            emit.linef( "static ::sw::LayoutSchema s_replicatedSchema( %#, %#, %#, nullptr, nullptr, nullptr );", tableArgs.first, CodeEmit::quoted( plan._replicatedCanonical ), tableArgs.second );
            pReplicated = "&s_replicatedSchema";
        }

        if ( plan._bEligible == SW_FALSE )
        {
            emit.linef( "static ::sw::LayoutSchema s_layoutSchema( %#, %# );", CodeEmit::quoted( plan._reason ), pReplicated );
        }
        else
        {
            const ParsedTypeInfo&      type      = _header._listType[typeIndex];
            const pair<string, string> tableArgs = LayoutSchemaGeneratorInternal::emitTables( emit, plan._full, "s_arrLayout", listEmittedEnum );

            string baseCast = "nullptr";
            if ( plan._bHasBase == SW_TRUE )
            {
                StringBuilder<constant::buffer::kMax1024> text;
                text.appendFormat( "[]( const void* pObject ) -> const void* { return static_cast<const ::%#*>( static_cast<const ::%#*>( pObject ) ); }", type._parentFullyQualifiedName,
                                   type._fullyQualifiedName );
                baseCast = text.toString();
            }
            // 읽기 검사는 타입 서술자와 같은 함수다(`REFLECT( ReadValidate = fn )` 이 없으면 nullptr). 에디터 데이터 검증(`DataValidator`)은 읽기 끝에 돌지 않는다.
            emit.linef( "static ::sw::LayoutSchema s_layoutSchema( %#, %#, %#, %#, %#, %# );", tableArgs.first, CodeEmit::quoted( plan._canonical ), tableArgs.second, baseCast,
                        type._readValidate.empty() ? "nullptr" : "kReadValidate", pReplicated );
        }
    }

    string LayoutSchemaGenerator::makeSchemaLine( const size_t typeIndex ) const
    {
        const TypePlan&                           plan = _listPlan[typeIndex];
        StringBuilder<constant::buffer::kMax1024> line;
        if ( plan._bEligible == SW_TRUE )
            line.appendFormat( "%# | %#", _header._listType[typeIndex]._fullyQualifiedName, plan._canonical );
        else
            line.appendFormat( "%# | (not eligible) %#", _header._listType[typeIndex]._fullyQualifiedName, plan._reason );
        return line.toString();
    }

    string LayoutSchemaGenerator::makeDumpLine( const size_t typeIndex ) const
    {
        const TypePlan&                           plan = _listPlan[typeIndex];
        StringBuilder<constant::buffer::kMax1024> line;
        if ( plan._bEligible == SW_TRUE )
            line.appendFormat( "  LAYOUT schema: eligible  %#", plan._canonical );
        else
            line.appendFormat( "  LAYOUT schema: not eligible - %#", plan._reason );
        return line.toString();
    }

    LayoutSchemaBound::LayoutSchemaBound() noexcept
        : _text{}
        , _ownerFullyQualifiedName{}
        , _fieldName{}
        , _value{ 0.0 }
        , _scopeDepth{ 0 }
        , _bPresent{ SW_FALSE }
        , _bLiteral{ SW_FALSE }
        , _bNegate{ SW_FALSE }
    {
    }

    LayoutSchemaGenerator::Tables::Node::Node() noexcept
        : _call{}
        , _listChild{}
        , _childArgs{ ChildArgs::None }
    {
    }

    LayoutSchemaGenerator::Tables::Node::Node( string call, const ChildArgs childArgs ) noexcept
        : _call{ std::move( call ) }
        , _listChild{}
        , _childArgs{ childArgs }
    {
    }

    LayoutSchemaEmitState::LayoutSchemaEmitState( const ParsedHeader& header, const string& sourcePath, const ParsedTypeInfo& root )
        : _pHeader{ &header }
        , _pSourcePath{ &sourcePath }
        , _pRoot{ &root }
        , _tables{}
        , _listScope{}
        , _listInlineFullyQualifiedName{}
        , _listResolvedFullyQualifiedName{}
        , _reason{}
        , _unresolvedName{}
        , _unresolvedMember{}
        , _unresolvedLine{ 0 }
        , _bError{ SW_FALSE }
    {
    }

    void LayoutSchemaEmitState::reportError( const ParsedPropertyInfo& prop, const string_view message )
    {
        SW_PARSER_LOG_ERROR_AT( "LayoutSchemaGenerator.ERRORLayoutSchema", ParsedHeader::makeSourceSite( *_pSourcePath, prop._line ), "layout schema of '%#::%#': %#",
                                _pRoot->_fullyQualifiedName, prop._memberName, message );
        _bError = SW_TRUE;
    }

    void LayoutSchemaEmitState::markIneligible( const ParsedPropertyInfo& prop, const string_view reason )
    {
        if ( _reason.empty() == false )
            return;
        StringBuilder<constant::buffer::kMax512> b;
        b.appendFormat( "field '%#': %#", prop._memberName, reason );
        _reason = b.toString();
    }

    uint32 LayoutSchemaEmitState::addDependency( const string& fieldName, const string& fullyQualifiedName )
    {
        vector<pair<string, string>>& listDependency = _tables._listDependency;
        const optional<uint32>        found          = VectorUtil::findIndexIf<uint32>( listDependency, [&fullyQualifiedName]( const pair<string, string>& dependency )
        { return dependency.second == fullyQualifiedName; } );
        if ( found.has_value() )
            return *found;
        listDependency.emplace_back( fieldName, fullyQualifiedName );
        return static_cast<uint32>( listDependency.size() - 1 );
    }

    void LayoutSchemaEmitState::addEnum( const ParsedLayoutEnum& enumInfo )
    {
        const bool bListed = ContainerUtil::containsIf( _tables._listEnum, [&enumInfo]( const ParsedLayoutEnum* pEnum )
        { return pEnum->_fullyQualifiedName == enumInfo._fullyQualifiedName; } );
        if ( bListed == false )
            _tables._listEnum.push_back( &enumInfo );
    }

    void LayoutSchemaEmitState::emitProperties( const ParsedTypeInfo& type, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
    {
        _listScope.push_back( LayoutSchemaScopeFrame{ &type, 0 } );
        for ( size_t index = 0; index < type._listProperty.size(); ++index )
        {
            _listScope.back()._limit = index;
            LayoutSchemaGeneratorInternal::emitProperty( *this, type, type._listProperty[index], outCanonical, outListNode );
        }
        _listScope.pop_back();
    }

    void LayoutSchemaEmitState::emitInlineProperties( const ParsedTypeInfo& nested, LayoutCanonicalBuilder& outCanonical, vector<LayoutSchemaGenerator::Tables::Node>& outListNode )
    {
        _listInlineFullyQualifiedName.push_back( nested._fullyQualifiedName );
        emitProperties( nested, outCanonical, outListNode );
        _listInlineFullyQualifiedName.pop_back();
        // 펼친 타입이 혼자서는 풀지 못하던 바깥 범위 이름을 여기서 풀었습니다. 그 타입의 "바깥 이름" 오류는 사라집니다.
        if ( _bError == SW_FALSE )
            _listResolvedFullyQualifiedName.push_back( nested._fullyQualifiedName );
    }

    ReadResult LayoutSchemaEmitState::resolveRangeName( const ParsedPropertyInfo& prop, const string& name, const bool bIntegerSite, const bool bDurationSite,
                                                        LayoutSchemaBound& outBound )
    {
        for ( size_t frameIndex = _listScope.size(); frameIndex > 0; --frameIndex )
        {
            const LayoutSchemaScopeFrame&     frame        = _listScope[frameIndex - 1];
            const vector<ParsedPropertyInfo>& listProperty = frame._pType->_listProperty;
            for ( size_t index = 0; index < listProperty.size(); ++index )
            {
                const ParsedPropertyInfo& candidate = listProperty[index];
                if ( candidate._memberName != name )
                    continue;
                if ( index >= frame._limit )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "range field '%#' must be declared before this field - the reader needs its value first", name );
                    reportError( prop, message.view() );
                    return ReadResult::Invalid;
                }
                using ValueType           = ParsedPropertyInfo::LayoutType::ValueType;
                const ValueType type      = candidate._layoutType != nullptr ? candidate._layoutType->_type : ValueType::Ineligible;
                const bool      bDuration = candidate._layoutType != nullptr && candidate._layoutType->_bDuration == SW_TRUE;
                const bool      bNumeric  = LayoutSchemaGeneratorInternal::getValueTypeInfo( type )._bNumber;
                const bool      bStored   = candidate._bNoSave == SW_FALSE && candidate._bIsBitField == SW_FALSE;
                // 시간 길이 칸의 메모리는 나노초이고 다른 수 칸은 제 단위다. 한쪽만 시간 길이면 같은 수가 다른 길이를 뜻한다.
                if ( bDuration != bDurationSite )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "range field '%#' and this field differ in type - a Duration field takes its range only from another Duration field (memory is nanoseconds, other numbers are in their own unit)",
                                  name );
                    reportError( prop, message.view() );
                    return ReadResult::Invalid;
                }
                if ( ( bNumeric && bStored ) == false )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "range field '%#' must be a non-transient integer or floating-point field", name );
                    reportError( prop, message.view() );
                    return ReadResult::Invalid;
                }
                if ( bIntegerSite && type != ValueType::Integer )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "range field '%#' is floating-point but this field is an integer - the fraction would be cut", name );
                    reportError( prop, message.view() );
                    return ReadResult::Invalid;
                }
                outBound._ownerFullyQualifiedName = frame._pType->_fullyQualifiedName;
                outBound._fieldName               = name;
                outBound._scopeDepth              = static_cast<uint32>( frameIndex - 1 );
                return ReadResult::Read;
            }
        }
        return ReadResult::Missing;
    }

    bool LayoutSchemaEmitState::tryResolveBounds( const ParsedPropertyInfo& prop, const string& text, const bool bInteger, const bool bDuration,
                                                  vector<LayoutSchemaBound>& outListBound )
    {
        outListBound.clear();
        if ( text.empty() )
        {
            outListBound.emplace_back();
            return true;
        }
        for ( const ParsedPropertyInfo::RangeExpr::Term& term : ParsedPropertyInfo::RangeExpr::splitTerms( text ) )
        {
            LayoutSchemaBound bound;
            bound._bPresent = SW_TRUE;
            bound._text     = string( term._text );
            if ( term._type == ParsedPropertyInfo::RangeExpr::Term::Type::Invalid )
            {
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message, "range term '%#' is not a number", bound._text );
                reportError( prop, message.view() );
                return false;
            }
            if ( term._type == ParsedPropertyInfo::RangeExpr::Term::Type::Number )
            {
                bound._value    = term._number;
                bound._bLiteral = SW_TRUE;
                // 경계는 float32 로 보관합니다(`PropertyMetadata::_minRange`). 정수 경계는 float32 로 정확히 나타나야 두 형식이 같은 값을 봅니다.
                const bool bWholeNumber = MathUtil::floor( bound._value ) == bound._value;
                const bool bExact       = static_cast<float64>( static_cast<float32>( bound._value ) ) == bound._value;
                if ( bInteger && bWholeNumber == false )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "integer range term '%#' is not a whole number", bound._text );
                    reportError( prop, message.view() );
                    return false;
                }
                if ( bInteger && bExact == false )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "integer range term '%#' is not exactly representable as float32 - Min/Max are stored as float32", bound._text );
                    reportError( prop, message.view() );
                    return false;
                }
                outListBound.push_back( std::move( bound ) );
                continue;
            }

            const bool       bNegative = term._bNegate == SW_TRUE;
            const string     name( term._name );
            const ReadResult result = resolveRangeName( prop, name, bInteger, bDuration, bound );
            if ( result == ReadResult::Invalid )
                return false;
            if ( result == ReadResult::Missing )
            {
                if ( _listScope.size() > 1 )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "range name '%#' is not a field of this type or of any enclosing type", name );
                    reportError( prop, message.view() );
                    return false;
                }
                // 자기 타입에는 없습니다. 같은 헤더의 바깥 타입이 펼치며 풀 수 있고, 그 타입 혼자서는 스키마가 없습니다.
                if ( _unresolvedName.empty() )
                {
                    _unresolvedName   = name;
                    _unresolvedMember = prop._memberName;
                    _unresolvedLine   = prop._line;
                }
                fixed_string<constant::buffer::kMax512> reason;
                formatstring( reason, "range name '%#' refers to a field of an enclosing type", name );
                markIneligible( prop, reason.view() );
                return false;
            }
            bound._bNegate = bNegative ? SW_TRUE : SW_FALSE;
            outListBound.push_back( std::move( bound ) );
        }
        return true;
    }
} // namespace sw
