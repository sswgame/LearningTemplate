#include "pch.h"

#include "Programs/ReflectionParser/Emit/TypeDescGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Emit/FunctionDescGenerator.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Emit/LayoutSchemaGenerator.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    namespace
    {
        struct TypeDescGeneratorInternal
        {
            /** @brief 서술자에 잇는 조각 `.<함수>( <인자> )` 입니다(`TypeDesc::with<칸>`). */
            static string makeCall( const utf8* pFunction, const string_view argument )
            {
                StringBuilder<constant::buffer::kMax256> b;
                b.appendFormat( ".%#( %# )", pFunction, argument );
                return b.toString();
            }

            /** @brief 생성 코드에 넣을 `sw::ContainerCategory::X` 식입니다. */
            static string makeContainerCategoryExpr( const ContainerCategory category ) { return CodeEmit::enumeratorExpr( "sw::ContainerCategory", ReflectionNameUtil::toString( category ) ); }

            /** @brief 바깥 컨테이너에서 한 겹 벗길 멤버 이름(mapped_type / value_type)입니다. */
            static const utf8* getElementTypeMember( const ContainerCategory outerCategory ) noexcept
            {
                return ( outerCategory == ContainerCategory::Map ) ? constant::reflection::kMappedType : constant::reflection::kValueType;
            }

            /**
             * @brief `Min` · `Max` 글이 이 타입의 필드 하나(`_halfSize`, `-_halfSize`)이면 그 필드와 부호를 찾습니다.
             * @return 그 필드입니다. 숫자 · 성분 목록 · 이 타입에 없는 이름(바깥 타입의 필드)이면 nullptr 입니다. 그 꼴은 레이아웃 스키마만 씁니다.
             */
            static const ParsedPropertyInfo* findOwnRangeField( const ParsedTypeInfo& typeInfo, const string& text, bool& outbNegate )
            {
                const vector<AnnotationFieldType::Range::Term> listTerm = AnnotationFieldType::Range::splitTerms( text );
                if ( listTerm.size() != 1 || listTerm.front()._type != AnnotationFieldType::Range::Term::Type::Field )
                    return nullptr;
                const ParsedPropertyInfo* pField = typeInfo.findProperty( listTerm.front()._name );
                if ( pField != nullptr )
                    outbNegate = listTerm.front()._bNegate == SW_TRUE;
                return pField;
            }

            /** @brief 필드 이름 꼴 경계를 인스턴스에서 읽는 함수(`PropertyMetadata::_pReadMinRange` 등)의 람다입니다. 그 꼴이 아니면 `nullptr` 입니다. 읽기 공통 끝도 지키므로 Shipping 에도 냅니다. */
            static string makeRangeReader( const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& site, const string& text )
            {
                bool                      bNegate = false;
                const ParsedPropertyInfo* pField  = findOwnRangeField( typeInfo, text, bNegate );
                if ( pField == nullptr )
                    return string( "nullptr" );
                // 접근자 프로퍼티는 메서드를 부른다(`_pValueAccessor` 와 같은 규칙). 이름이 틀리거나 숫자가 아닌 필드면 생성된 코드가 컴파일되지 않는다.
                // 단위 인자는 시간 길이 경계를 받는 칸의 단위로 세게 한다. 한쪽만 시간 길이면 `toRangeNumber` 의 static_assert 가 멈춘다.
                StringBuilder<constant::buffer::kMax512> b;
                b.appendFormat( "[]( const void* pInstance ) -> ::float64 { return %#PropertyMetadata::toRangeNumber< %# >( static_cast<const Self*>( pInstance )->%#%# ); }",
                                bNegate ? "-" : "", findSiteDurationUnitNanoseconds( site ), pField->_memberName, pField->_bIsAccessor == SW_TRUE ? "()" : "" );
                return b.toString();
            }

            /** @brief 범위를 받는 칸 @p site 가 시간 길이(컨테이너면 원소)이면 `Units` 한 단위의 나노초 수이고, 아니면 0 입니다. */
            static int64 findSiteDurationUnitNanoseconds( const ParsedPropertyInfo& site )
            {
                const bool bDuration = site._layoutType != nullptr && site._layoutType->getLeaf()._bDuration == SW_TRUE;
                return bDuration ? site.getDurationUnitNanoseconds() : 0;
            }

            /** @brief 인스턴스 `o` 에서 그 이름의 값을 읽는 C++ 식입니다. 이 타입의 접근자 프로퍼티면 메서드를 부르고, 기반의 이름은 필드로 읽는다(틀리면 컴파일 오류). */
            static string makeMemberRead( const ParsedTypeInfo& typeInfo, const string_view name )
            {
                const ParsedPropertyInfo*                pOwn  = typeInfo.findProperty( name );
                const bool                               bCall = pOwn != nullptr && pOwn->_bIsAccessor == SW_TRUE;
                StringBuilder<constant::buffer::kMax128> b;
                b.appendFormat( "o.%#%#", name, bCall ? "()" : "" );
                return b.toString();
            }

            /**
             * @brief `EditCondition` · `VisibleCondition` 식(꼴은 `DeclarationValidator::isEditConditionWellFormed` 가 봤다)을 인스턴스 `o` 에 대한 C++ bool 식으로 바꿉니다.
             * @details 열거자는 그 칸의 타입으로 한정한다(`decltype`) — 없는 이름 · 없는 열거자는 생성된 코드의 컴파일 오류다.
             *          언리얼 `EditCondition` 은 글을 에디터가 런타임에 풀어 틀린 이름이 조용히 무시된다.
             */
            static string makeEditConditionExpr( const ParsedTypeInfo& typeInfo, const string_view rawText )
            {
                const ParsedEditCondition condition = ParsedEditCondition::split( rawText );
                if ( condition.isComparison() == false )
                {
                    StringBuilder<constant::buffer::kMax256> b;
                    b.appendFormat( "%#static_cast<bool>( %# )", condition._bNegate == SW_TRUE ? "!" : "", makeMemberRead( typeInfo, condition._subject ) );
                    return b.toString();
                }
                const string                             read = makeMemberRead( typeInfo, condition._subject );
                int64                                    number{ 0 };
                StringBuilder<constant::buffer::kMax256> b;
                if ( StringUtil::parseInt64( condition._value, number ) )
                {
                    b.appendFormat( "static_cast<::int64>( %# ) %# %#", read, condition._op, condition._value );
                    return b.toString();
                }
                // 한정해 적어도(`Mode::Orbit`) 끝 이름을 칸의 타입으로 다시 한정한다 — 적은 한정자가 다른 열거형이어도 칸과 맞춘다.
                b.appendFormat( "%# %# ::std::decay_t<decltype( %# )>::%#", read, condition._op, read, TypeSpelling::getScopeLeaf( condition._value ) );
                return b.toString();
            }

            /** @brief 프로퍼티의 선언 타입 식(`decltype( Self::m )`, 접근자면 반환 참조의 대상)입니다. `Self` 는 서술자 함수의 그 타입이다. */
            static string makePropertyDeclType( const ParsedPropertyInfo& prop )
            {
                // 접근자 프로퍼티(값이 객체 밖)는 필드가 없다. 선언 타입은 메서드가 돌려주는 참조의 대상이다.
                StringBuilder<constant::buffer::kMax256> b;
                if ( prop._bIsAccessor == SW_TRUE )
                    b.appendFormat( "std::remove_reference_t<decltype( std::declval<Self&>().%#() )>", prop._memberName );
                else
                    b.appendFormat( "decltype( Self::%# )", prop._memberName );
                return b.toString();
            }
        };
    } // namespace

    TypeDescGenerator::TypeDescGenerator( const LayoutSchemaGenerator& layoutSchema, const ParserSession& session, const string_view moduleName )
        : _layoutSchema{ layoutSchema }
        , _session{ session }
        , _moduleName{ moduleName }
    {
    }

    bool TypeDescGenerator::needsStateValue( const ParsedPropertyInfo& prop ) const
    {
        // 상태 형식 안쪽 구조체의 칸은 `RuntimeState` 표시 없이 NoSave 만 빼고 실린다(`StateIO.cpp` 의 `isCarried`) — 묶는 규칙도 같아야 안쪽 `Countdown` 칸이 코덱을 받는다.
        // 상태 코덱(`StateIO`)은 Engine 이다 — 그 아래 층 산출물은 묶지 않는다.
        const bool bNotCarried = _session._bBelowEngine || prop._bNoSave || prop._bIsBitField == SW_TRUE || prop._bIsAccessor == SW_TRUE;
        if ( bNotCarried )
            return false;
        return _session._typeNameMap.findTraits( prop.getLeafTypeName() ) == nullptr;
    }

    bool TypeDescGenerator::hasStateValueProperty( const ParsedTypeInfo& typeInfo ) const
    {
        return ContainerUtil::containsIf( typeInfo._listProperty, [this]( const ParsedPropertyInfo& prop )
        { return needsStateValue( prop ); } );
    }

    void TypeDescGenerator::emitTypeAutoRegister( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo, const size_t typeIndex ) const
    {
        const string typeIdentifier = CodeEmit::sanitizeIdentifier( typeInfo._fullyQualifiedName );
        string       keyDeclaration;
        const string descProviderKey = CodeEmit::makeDescProviderKey( typeInfo._bHidden == SW_TRUE, false, typeIdentifier, typeInfo._fullyQualifiedName, keyDeclaration );
        // 개발 전용 형식(`REFLECT( DevReflect )`)은 등록기 전체가 개발 구성에만 든다 — 배포 구성의 등록 · 형식 정보 · 레이아웃 스키마는 그대로다.
        if ( typeInfo._bDevReflect )
            outBuffer.appendFormat( "%#\n", emitdirective::kIfNotShipping );
        outBuffer.append( keyDeclaration );
        outBuffer.appendFormat( "\t// ── %#\n\ttemplate <>\n\tstruct DescProvider<%#>\n\t{\n\t\tstatic const ::sw::TypeDesc& getDesc()\n\t\t{\n\t\t\tusing Self = %#;\n",
                                typeInfo._fullyQualifiedName, descProviderKey, typeInfo._fullyQualifiedName );

        CodeEmit emit( outBuffer );
        emit.push( 3 );

        // `StaticType()` 의 놓친 경로는 헤더 인라인이라 컴파일러가 잘라 낸 이름(`swStaticTypeName`)으로 레지스트리를 찾는다. 등록 이름과 어긋나면 여기서 컴파일이 멈춘다.
        if ( typeInfo.needsTypeAPI() )
        {
            emit.linef( "static_assert( Self::swStaticTypeName().isSame( %# ), \"REFLECT_BODY type name of %# differs from its registered fully qualified name - StaticType() would not find it\" );",
                        CodeEmit::quoted( typeInfo._fullyQualifiedName ), typeInfo._fullyQualifiedName );
        }

        // 서술자에 이을 조각이며 적은 것만 잇는다(`TypeDesc::with<칸>`). 부모는 리플렉션된 형식일 때만 적는다. 리플렉션 밖 기반(`Subsystem` 같은 Core 인터페이스)은
        // 등록부 사슬에 없어 끊긴 고리가 된다(언리얼 UCLASS 사슬도 UObject 계열 기반만 잇는다).
        vector<string> listPart;
        {
            // 컴포넌트 · 상태 함수 특성은 Engine 이 본다 — 그 아래 층 형식은 둘 다 가질 수 없어 서술자 바탕만 쓴다.
            const utf8* const                        pHead = _session._bBelowEngine ? "::sw::TypeDesc::of<Self>" : "::sw::generated::GeneratedTypeUtil::makeTypeDesc<Self>";
            StringBuilder<constant::buffer::kMax512> head;
            head.appendFormat( "%#( %#, %#, %#, %# )", pHead, CodeEmit::quoted( typeInfo._name ), CodeEmit::quoted( typeInfo._fullyQualifiedName ),
                               CodeEmit::quoted( typeInfo._bParentReflected == SW_TRUE ? typeInfo._parentFullyQualifiedName : string{} ), CodeEmit::quoted( _moduleName ) );
            listPart.push_back( head.toString() );
        }
        vector<string> listFlag;
        if ( typeInfo._bAbstract )
            listFlag.emplace_back( "Abstract" );
        if ( typeInfo._bStatic )
            listFlag.emplace_back( "Static" );
        if ( typeInfo._bDevReflect )
            listFlag.emplace_back( "DevReflect" ); // 런타임 이름 조회 · 순회가 이 형식을 건너뛴다(`TypeDescFlag::DevReflect`)
        if ( typeInfo._bInterface )
        {
            listFlag.emplace_back( "Interface" );
            // 리플렉션 인터페이스는 상태 없는 계약이다 — 칸이 붙으면(크기가 vptr 하나를 넘으면) 컴파일이 멈춘다(파서의 데이터 멤버 검사가 놓친 기반 · 정렬까지).
            emit.linef( "static_assert( std::is_abstract_v<Self> && std::is_polymorphic_v<Self> && sizeof( Self ) == sizeof( void* ), "
                        "\"REFLECT( Interface ) %# holds state - an interface is pure virtual functions only; move the state to the implementing component\" );",
                        typeInfo._name );
        }
        if ( listFlag.empty() == false )
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withFlags", CodeEmit::flagExpr( listFlag, "TypeDescFlag" ) ) );
        // 타입의 저장 판(`REFLECT( Version = … )`) — 상수 이름이면 그 이름을 그대로 쓴다(값은 컴파일러가 푼다)
        const string& versionName = typeInfo._version._constantName;
        if ( versionName.empty() == false || typeInfo._version._value != 0 )
        {
            StringBuilder<constant::buffer::kMax256> version;
            if ( versionName.empty() == false )
                version.appendFormat( "static_cast<::uint32>( %# )", versionName );
            else
                version.appendFormat( "%#u", typeInfo._version._value );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withVersion", version.view() ) );
        }
        // 내보낸 인터페이스 한 줄 = 표 한 칸(이름, 포트 오프셋). 포트가 그 인터페이스를 잇는지는 컴파일러가 본다 — 오프셋으로 되돌리는 캐스트의 전제다.
        if ( typeInfo._listInterfaceExport.empty() == false )
        {
            for ( const ParsedTypeInfo::InterfaceExport& entry : typeInfo._listInterfaceExport )
            {
                emit.linef( "static_assert( std::is_base_of_v<::%#, decltype( Self::%# )>, \"port %# must derive from %#\" );", entry._interfaceFullyQualifiedName, entry._portMember,
                            entry._portMember, entry._interfaceSpelling );
            }
            emit.line( "static constexpr TypeDesc::InterfaceDesc kArrInterface[] =" );
            emit.line( "{" );
            emit.push();
            for ( const ParsedTypeInfo::InterfaceExport& entry : typeInfo._listInterfaceExport )
            {
                emit.linef( "{ %#, static_cast<::uint32>( offsetof( Self, %# ) ) },", CodeEmit::quoted( entry._interfaceFullyQualifiedName ), entry._portMember );
            }
            emit.pop();
            emit.line( "};" );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withInterfaces", "kArrInterface" ) );
        }
        // 컴포넌트 생성 함수는 타입 줄의 칸이다(언리얼 `UClass` 의 생성자 칸과 같은 자리). 이름으로 만드는 길은 이 칸만 본다.
        // 람다로 감싼다 — 내보낸 클래스(`GameObject`)의 함수 주소를 상수 식에 바로 쓰면 가져오는 DLL 에서 상수가 아닐 수 있다.
        if ( typeInfo.needsComponentFactory() )
        {
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withAddComponent",
                                                                     "[]( void* pOwner ) -> void* { return ::sw::GameObject::addComponentForReflection<Self>( pOwner ); }" ) );
        }
        // 읽기 검사(`ReadValidate`)는 배포에서도 돌고 고정 배치 코덱이 같은 함수를 부른다. 에디터 데이터 검증은 개발 모듈의 `DataValidator` 등록이라 생성 코드에 없다.
        if ( typeInfo._readValidate.empty() == false )
        {
            emit.linef( "static constexpr ::sw::ReflectValidateFunction kReadValidate = %#;", makeValidateLambda( typeInfo._readValidate ) );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withReadValidate", "kReadValidate" ) );
        }
        // 값 하나로 싣는 형식은 함수 표를 잇는다. 표가 있는 형식은 런타임이 구조체로 풀지 않는다(`TypeInfo::isStruct`).
        if ( typeInfo._bValue )
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withValueOps", "&::sw::ReflectValueOpsOf<Self>::kOps" ) );
        const auto addTextTable = [&emit, &listPart]( const utf8* pTableName, const utf8* pWith, const vector<string>& listText )
        {
            if ( listText.empty() )
                return;
            emit.textTable( pTableName, listText );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( pWith, pTableName ) );
        };
        addTextTable( "kRemovedFieldNames", "withRemovedFieldNames", typeInfo._listRemovedProperty );
        addTextTable( "kArrTypeAlias", "withAliases", CodeEmit::makeAliasList( typeInfo._listAlias, typeInfo._fullyQualifiedName ) );
        addTextTable( "kRetiredTypeNames", "withRetiredTypeNames", typeInfo._listRemovedType );

        emitPropertyTable( emit, typeInfo );
        if ( typeInfo._listProperty.empty() == false )
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withProperties", "kArrProperty" ) );
        // 개발 구성 칸 표는 배포에 없다. 사슬 끝은 늘 `withLayoutSchema` 라 가운데 줄을 갈라도 된다.
        if ( typeInfo._listDevProperty.empty() == false )
        {
            listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withDevProperties", "kArrDevProperty" ) );
            listPart.push_back( emitdirective::kEndif );
        }
        const FunctionDescGenerator functionGenerator( _session );
        if ( typeInfo._listEvent.empty() == false )
        {
            functionGenerator.emitEventList( emit, typeInfo );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withEvents", "kArrEvent" ) );
        }
        if ( typeInfo._listMethod.empty() == false )
        {
            functionGenerator.emitMethodList( emit, typeInfo );
            const bool bDevOnlyTable = FunctionDescGenerator::isDevOnlyMethodTable( typeInfo );
            if ( bDevOnlyTable )
                listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withMethods", "kArrMethod" ) );
            if ( bDevOnlyTable )
                listPart.push_back( emitdirective::kEndif );
        }
        // 개발 메서드 표도 개발 구성에만 든다(칸 표와 같은 자리). 사슬 끝은 늘 `withLayoutSchema` 다.
        if ( typeInfo._listDevMethod.empty() == false )
        {
            functionGenerator.emitDevMethodList( emit, typeInfo );
            listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( TypeDescGeneratorInternal::makeCall( "withDevMethods", "kArrDevMethod" ) );
            listPart.push_back( emitdirective::kEndif );
        }
        // 고정 배치 스키마(`LayoutSchema`)는 Engine 직렬화라 그 아래 층 형식에는 없다(`LayoutSerializer::findSchema` 가 이름을 대고 거절한다).
        if ( _session._bBelowEngine == false )
            _layoutSchema.emitRegistration( emit, typeIndex );
        listPart.push_back( TypeDescGeneratorInternal::makeCall( "withLayoutSchema", _session._bBelowEngine ? "nullptr" : "&s_layoutSchema" ) );

        emit.line( "static constexpr TypeDesc kType =" );
        emit.push();
        for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
        {
            emit.linef( "%#%#", listPart[partIndex], partIndex + 1 == listPart.size() ? ";" : "" );
        }
        emit.pop();
        outBuffer.appendFormat( "\t\t\treturn kType;\n\t\t}\n\t};\n\tstatic ::sw::TypeAutoRegister s_%#_autoRegister{ &DescProvider<%#>::getDesc };\n", typeIdentifier, descProviderKey );
        if ( typeInfo._bDevReflect )
            outBuffer.appendFormat( "%#\n", emitdirective::kEndif );
        outBuffer.append( "\n" );
    }

    void TypeDescGenerator::emitTickBatchRegistration( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo ) const
    {
        // 등록 줄 모양은 틱 런타임(5-3)이 정한 `SW_REGISTER_TICK_TYPE( 타입, 모드 )` 하나다 — 손 등록과 같은 줄. 모드를 적지 않은 형식은 `TickBatchOf::makeDeclaredTickEntry` 줄이고,
        // 틱 함수를 직접 선언했는지는 그 줄이 컴파일에서 정한다(생성기는 메서드 이름 · 인자 수를 보지 않는다).
        if ( typeInfo.needsTickRegistration() == false )
            return;
        CodeEmit emit( outBuffer );
        emit.push( 1 );
        const string id = CodeEmit::sanitizeIdentifier( typeInfo._fullyQualifiedName );
        if ( typeInfo._tickMode.empty() )
        {
            emit.linef( "static ::sw::TickBatchAutoRegister s_%#_tickBatch{ ::sw::TickBatchOf<%#>::makeDeclaredTickEntry() };", id, typeInfo._fullyQualifiedName );
            emit.line( "" );
            return;
        }
        // 생성 이름공간(`sw::generated`)은 `sw` 안이라 `sw` 바로 아래 타입은 짧은 이름으로 닿는다. 다른 이름공간의 타입은 매크로가 이름을 붙여 쓰지 못해(토큰 붙이기) 같은 줄을 펼쳐 쓴다.
        const string_view qualifiedName     = typeInfo._fullyQualifiedName;
        const bool        bEngineScopeChild = StringUtil::startsWith( qualifiedName, TypeSpelling::kEngineScopePrefix ) &&
                                              qualifiedName.substr( TypeSpelling::kEngineScopePrefix.size() ) == string_view( typeInfo._name );
        if ( bEngineScopeChild )
        {
            emit.linef( "SW_REGISTER_TICK_TYPE( %#, %# );", typeInfo._name, typeInfo._tickMode );
        }
        else
        {
            emit.linef( "static ::sw::TickBatchAutoRegister s_%#_tickBatch{ ::sw::TickBatchRegistrySubsystem::Entry{ &%#::StaticType, &::sw::TickBatchOf<%#>::tickRange, ::sw::TickMode::%# } };",
                        id, typeInfo._fullyQualifiedName, typeInfo._fullyQualifiedName, typeInfo._tickMode );
        }
        emit.line( "" );
    }
    string TypeDescGenerator::makeValidateLambda( const string& name )
    {
        StringBuilder<constant::buffer::kMax256> b;
        b.appendFormat( "[]( const void* pInstance, ::sw::ValidationContext& context ) { static_cast<Self*>( const_cast<void*>( pInstance ) )->%#( context ); }", name );
        return b.toString();
    }

    string TypeDescGenerator::emitPropertyMetadata( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
    {
        AnnotationOutput output = AnnotationOutput::collectRuntime( prop );
        // 범위는 경계마다 값과 "있음" 표시가 함께 가는 Manual 필드다. 적힌 쪽만 낸다 — 표시가 하나면 `Min` 만 적어도
        // 위 경계(기본 1)까지 나가 인스펙터가 그 값을 1 에서 막는다.
        const optional<float32>& minRange = prop._minRangeExpr._number;
        const optional<float32>& maxRange = prop._maxRangeExpr._number;
        if ( minRange.has_value() )
            output._listFlag.emplace_back( "HasMinRange" );
        if ( maxRange.has_value() )
            output._listFlag.emplace_back( "HasMaxRange" );
        // 칸 형식 · `XMLForm` 의 낱말에서 온 XML 자리다(낱말은 `DeclarationValidator::validatePropertyFlags` 가 먼저 봤다).
        if ( prop._bExtraAttributes != SW_FALSE )
            output._listFlag.emplace_back( "ExtraAttributes" );
        if ( prop.isRepeatedElement() )
            output._listFlag.emplace_back( "RepeatedElement" );
        if ( prop.isElementText() )
            output._listFlag.emplace_back( "ElementText" );

        string textCells; // 값 묶음 뒤에 잇는 글 표 칸(`, 표, 개수`)
        if ( output._listText.empty() == false )
        {
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kArrMetaText%#", propIndex );
            StringBuilder<constant::buffer::kMax1024> rows;
            for ( const auto& [member, text] : output._listText )
            {
                rows.appendFormat( "{ &PropertyMetadata::%#, %# }, ", member, CodeEmit::quoted( text ) );
            }
            emit.linef( "static constexpr PropertyDesc::MetadataDesc::Text %#[] = { %#};", tableName.view(), rows.view() );
            StringBuilder<constant::buffer::kMax64> cellText;
            cellText.appendFormat( ", %#, %#u", tableName.view(), static_cast<uint32>( output._listText.size() ) );
            textCells = cellText.toString();
        }

        StringBuilder<constant::buffer::kMax128> maxCount;
        maxCount.appendFormat( "%#u", prop._maxCount._value ); // 상한은 스키마가 지키는 값 그대로다(상수 이름으로 적었으면 `PropertyResolver` 가 푼 값)
        // 단위는 상수 문맥에서 철자를 열거로 바꾼다 — 표에서 빠진 철자는 컴파일 오류다(검증은 `applyDisplayMeta` 가 먼저 했다).
        string unit( "ReflectUnitType::None" );
        if ( prop._units.empty() == false )
        {
            StringBuilder<constant::buffer::kMax128> unitExpr;
            unitExpr.appendFormat( "ReflectUnit::getRequiredTypeOf( %# )", CodeEmit::quoted( prop._units ) );
            unit = unitExpr.toString();
        }
        // 편집 · 표시 조건은 글이 아니라 컴파일된 판정이다 — 이름 · 철자가 틀리면 이 칸이 컴파일되지 않는다.
        // 이 표는 `DescProvider<T>`(모든 REFLECT 타입의 친구) 안이라 기반의 비공개 칸도 읽는다.
        string editCondition( "nullptr" );
        if ( prop.getConditionText().empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> b;
            b.appendFormat( "[]( const void* pInstance ) -> bool { const Self& o = *static_cast<const Self*>( pInstance ); return %#; }",
                            TypeDescGeneratorInternal::makeEditConditionExpr( typeInfo, prop.getConditionText() ) );
            editCondition = b.toString();
        }

        // 칸 차례는 엔진 `PropertyMetadataValues` 와 같다. 글 표는 그 묶음 뒤의 `PropertyDesc::MetadataDesc` 칸이다. 슬라이더 범위는 에디터 메타데이터다 — 개발 전용 단위가 낸다(`collectTypeEditorRows`).
        // 숫자가 아닌 경계 중 이 타입의 필드 하나를 가리키는 것은 인스턴스에서 읽는 함수다(인스펙터와 읽기 공통 끝이 그 값으로 막는다).
        const string cells = CodeEmit::cellList( {
            { CodeEmit::flagExpr( output._listFlag, "PropertyMetadataFlag" ), "PropertyMetadataFlag::None" },
            { minRange.has_value() ? CodeEmit::floatLiteral( *minRange ) : string( "0.0f" ), "0.0f" },
            { maxRange.has_value() ? CodeEmit::floatLiteral( *maxRange ) : string( "1.0f" ), "1.0f" },
            { unit, "ReflectUnitType::None" },
            { maxCount.toString(), "0u" },
            { TypeDescGeneratorInternal::makeRangeReader( typeInfo, prop, prop._minRangeExpr._text ), "nullptr" },
            { TypeDescGeneratorInternal::makeRangeReader( typeInfo, prop, prop._maxRangeExpr._text ), "nullptr" },
            { editCondition, "nullptr" },
        } );
        if ( cells.empty() && output._listText.empty() )
            return string( "nullptr" ); // 적은 것이 없는 프로퍼티는 공유 기본값을 쓴다(힙 없음, `ReflectMetadataBox`)
        emit.linef( "static constexpr PropertyDesc::MetadataDesc kMeta%#{ %#%#%#%# };", propIndex, cells.empty() ? "{" : "{ ", cells, cells.empty() ? "}" : " }", textCells );
        StringBuilder<constant::buffer::kMax64> address;
        address.appendFormat( "&kMeta%#", propIndex );
        return address.toString();
    }

    string TypeDescGenerator::emitPropertyContainer( CodeEmit& emit, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
    {
        if ( prop._container._bIsContainer == SW_FALSE )
            return string( "nullptr" );

        // 단계마다 상수 줄 하나이고 프로퍼티는 맨 바깥 줄을 가리킨다 — 안쪽이 먼저 있어야 바깥이 그 주소를 든다(아래에서 거꾸로 낸다).
        struct Level
        {
            string _category;
            string _typeName;
            string _elementTypeName;
            string _keyTypeName;
            string _wrapperExpr; ///< 래퍼 주소의 식
        };
        const auto makeWrapperType = [propIndex]( const string& containerType, const int32 depth )
        {
            StringBuilder<constant::buffer::kMax256> b;
            b.appendFormat( "sw::%#Wrapper<NestC%#_%#>", containerType, propIndex, depth );
            return b.toString();
        };
        emit.linef( "using NestC%#_0 = %#;", propIndex, TypeDescGeneratorInternal::makePropertyDeclType( prop ) );
        const ParsedPropertyInfo::ContainerNode& root        = prop._container;
        const string                             wrapperType = makeWrapperType( root._containerType, 0 );
        vector<Level>                            listLevel;
        listLevel.push_back( Level{ TypeDescGeneratorInternal::makeContainerCategoryExpr( root._containerCategory ), root._typeName, _session._typeNameMap.normalize( root._elementTypeName ), _session._typeNameMap.normalize( root._keyTypeName ), {} } );
        const ParsedPropertyInfo::ContainerNode* pNode            = root._elementNested.get();
        ContainerCategory                        previousCategory = root._containerCategory;
        int32                                    depth            = 1;
        // 깊이 한도는 두지 않는다 — 단계마다 앞 단계의 원소 형식 별칭(`NestC<프로퍼티>_<깊이>`)을 잇는 반복이라 몇 겹이든 같다. 예전 한도(3)는 넘는 단계를 조용히 잘랐다.
        while ( pNode != nullptr && pNode->_bIsContainer )
        {
            emit.linef( "using NestC%#_%# = typename NestC%#_%#::%#;", propIndex, depth, propIndex, depth - 1,
                        TypeDescGeneratorInternal::getElementTypeMember( previousCategory ) );
            StringBuilder<constant::buffer::kMax512> innerWrapper;
            innerWrapper.appendFormat( "&ContainerWrapperOf<%#>::kInstance", makeWrapperType( pNode->_containerType, depth ) );
            // 안쪽 단계의 키 이름은 정규화하지 않는다(예전 출력과 같다).
            listLevel.push_back( Level{ TypeDescGeneratorInternal::makeContainerCategoryExpr( pNode->_containerCategory ), pNode->_typeName, _session._typeNameMap.normalize( pNode->_elementTypeName ), pNode->_keyTypeName,
                                        innerWrapper.toString() } );
            previousCategory = pNode->_containerCategory;
            pNode            = pNode->_elementNested.get();
            ++depth;
        }
        // 표(`ReflectBuiltins.xxx` CONTAINER 줄)의 종류 · 역할이 래퍼 형식과 같은지 컴파일이 본다 — 어긋나면 이 칸의 생성 코드가 멈춘다.
        StringBuilder<constant::buffer::kMax512> wrapper;
        const ContainerTypeMap::Rule&            rule = *_session._containerTypeMap.findByWrapperStem( root._containerType ); // 줄기는 그 표의 줄에서 왔다(`PropertyResolver::fillContainerDetails`)
        wrapper.appendFormat( "ContainerWrapperOf<%#>::getChecked<%#, %#, %#>()", wrapperType, TypeDescGeneratorInternal::makeContainerCategoryExpr( rule._category ), rule._bState == SW_TRUE ? "true" : "false",
                              rule._bFixed == SW_TRUE ? "true" : "false" );
        listLevel.front()._wrapperExpr = wrapper.toString();
        for ( size_t level = listLevel.size(); level-- > 0; )
        {
            const Level&                             entry = listLevel[level];
            StringBuilder<constant::buffer::kMax128> next;
            if ( level + 1 < listLevel.size() )
                next.appendFormat( "&kNested%#_%#", propIndex, static_cast<uint32>( level + 1 ) );
            else
                next.append( "nullptr" );
            emit.linef( "static constexpr NestedContainerDesc kNested%#_%#{ %#, %#, %#, %#, %#, %# };", propIndex, static_cast<uint32>( level ), entry._category, CodeEmit::quoted( entry._typeName ),
                        CodeEmit::quoted( entry._elementTypeName ), CodeEmit::quoted( entry._keyTypeName ), entry._wrapperExpr, next.view() );
        }

        StringBuilder<constant::buffer::kMax64> address;
        address.appendFormat( "&kNested%#_0", propIndex );
        return address.toString();
    }

    string TypeDescGenerator::emitPropertyBinding( CodeEmit& emit, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
    {
        string aliasTable( "nullptr" );
        if ( prop._listAlias.empty() == false )
        {
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kAlias%#", propIndex );
            emit.textTable( tableName.view(), prop._listAlias );
            aliasTable = tableName.toString();
        }
        StringBuilder<constant::buffer::kMax64> aliasCount;
        aliasCount.appendFormat( "%#u", static_cast<uint32>( prop._listAlias.size() ) );

        // 값 자리는 메서드가 안다. 인자는 오프셋이 기준으로 삼는 객체 주소다(`PropertyInfo::getRawPointer`).
        string accessor( "nullptr" );
        if ( prop._bIsAccessor == SW_TRUE )
        {
            StringBuilder<constant::buffer::kMax256> b;
            b.appendFormat( "[]( void* pInstance ) -> void* { return std::addressof( static_cast<Self*>( pInstance )->%#() ); }", prop._memberName );
            accessor = b.toString();
        }
        // RepNotify 는 파서가 모양을 확인했다(`validateMemberFunctions`) — 이전 값을 받는 함수면 그 타입 그대로 넘긴다.
        string repNotify( "nullptr" );
        if ( prop._repNotify.empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> b;
            if ( prop._bRepNotifyTakesOldValue == SW_TRUE )
            {
                b.appendFormat( "[]( void* pInstance, const void* pOldValue ) { static_cast<Self*>( pInstance )->%#( *static_cast<const %#*>( pOldValue ) ); }", prop._repNotify,
                                TypeDescGeneratorInternal::makePropertyDeclType( prop ) );
            }
            else
            {
                b.appendFormat( "[]( void* pInstance, const void* ) { static_cast<Self*>( pInstance )->%#(); }", prop._repNotify );
            }
            repNotify = b.toString();
        }
        // 파서가 측정한 바이트를 박지 않는다 — 파서는 Debug 정의를 모르고 측정한다(`PropertyInfo::resolveBitField` 설명).
        string setBit( "nullptr" );
        if ( prop._bIsBitField == SW_TRUE )
        {
            StringBuilder<constant::buffer::kMax256> b;
            b.appendFormat( "[]( void* pInstance ) { static_cast<Self*>( pInstance )->%# = static_cast<%#>( 1 ); }", prop._memberName, TypeDescGeneratorInternal::makePropertyDeclType( prop ) );
            setBit = b.toString();
        }

        // 상태 칸의 값 형식이 자기 코덱을 내면(`StateIO::findStateValue`) 묶는다. 내장 표 줄은 표가 싣고, 열거 · 반사 구조체는 그 함수가 nullptr 을 낸다.
        string stateValue( "nullptr" );
        if ( needsStateValue( prop ) )
        {
            StringBuilder<constant::buffer::kMax256> b;
            b.appendFormat( "::sw::StateIO::findStateValue<decltype( Self::%# )>()", prop._memberName );
            stateValue = b.toString();
        }

        // 칸 차례는 엔진 `PropertyDesc::BindingDesc` 와 같다.
        const string cells = CodeEmit::cellList( {
            {                      CodeEmit::quotedOrNull( prop._handleTargetTypeName ), "nullptr"},
            {                                                                aliasTable, "nullptr"},
            {                                                     aliasCount.toString(),      "0u"},
            {                                                                  accessor, "nullptr"},
            {                                                                 repNotify, "nullptr"},
            {                                                                    setBit, "nullptr"},
            {prop._bIsBitField == SW_TRUE ? string( "sizeof( Self )" ) : string( "0u" ),      "0u"},
            {                                                                stateValue, "nullptr"},
            {                  string( prop._exactName.empty() == false ? "1u" : "0u" ),      "0u"},
        } );
        if ( cells.empty() )
            return string( "nullptr" );
        emit.linef( "static constexpr PropertyDesc::BindingDesc kBinding%#{ %# };", propIndex, cells );
        StringBuilder<constant::buffer::kMax64> address;
        address.appendFormat( "&kBinding%#", propIndex );
        return address.toString();
    }

    void TypeDescGenerator::emitPropertyTable( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        // PROPERTY() 에 값으로 담으면 안 되는 기반 타입은 `GeneratedCodeIncludes.h` 의 검사가 막는다(타입마다 한 줄, Engine 아래 층은 그 형식을 알 수 없어 없다).
        StringBuilder<constant::buffer::kMax1024> declTypes;
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            declTypes.append( declTypes.size() > 0 ? ", " : "" );
            declTypes.append( TypeDescGeneratorInternal::makePropertyDeclType( prop ) );
        }
        // 표 하나를 낸다. 곁 표는 칸 번호로 이름을 지어(`kMeta<번호>`) 개발 구성 칸은 일반 칸 뒤에 이어 번호를 매긴다.
        const auto emitTable = [&]( const utf8* pTableName, const vector<ParsedPropertyInfo>& listProperty, const uint32 firstIndex )
        {
            vector<string> listRow;
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                listRow.push_back( emitPropertyRow( emit, typeInfo, listProperty[propIndex], firstIndex + static_cast<uint32>( propIndex ) ) );
            }
            emit.linef( "static constexpr PropertyDesc %#[] =", pTableName );
            emit.line( "{" );
            emit.push();
            for ( const string& row : listRow )
            {
                emit.line( row );
            }
            emit.pop();
            emit.line( "};" );
        };
        if ( typeInfo._listProperty.empty() == false )
        {
            if ( _session._bBelowEngine == false )
                emit.linef( "static_assert( ::sw::generated::GeneratedTypeUtil::isEveryPropertyValueAllowed<%#>() );", declTypes.view() );
            emitTable( "kArrProperty", typeInfo._listProperty, 0 );
        }
        // 개발 구성 칸(`_listDevProperty`)은 따로 표를 내고 `#if !defined( SW_SHIPPING )` 안에 둔다 — 배포의 칸 · 서술자는 그대로다.
        if ( typeInfo._listDevProperty.empty() == false )
        {
            emit.line( emitdirective::kIfNotShipping );
            emitTable( "kArrDevProperty", typeInfo._listDevProperty, static_cast<uint32>( typeInfo._listProperty.size() ) );
            emit.line( emitdirective::kEndif );
        }
    }

    string TypeDescGenerator::emitPropertyRow( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
    {
        const string metadata  = emitPropertyMetadata( emit, typeInfo, prop, propIndex );
        const string container = emitPropertyContainer( emit, prop, propIndex );
        const string binding   = emitPropertyBinding( emit, prop, propIndex );
        // 비트필드는 `offsetof` 를 쓸 수 없다. 자리는 `resolveBitField` 가 이 구성의 실제 레이아웃에서 찾는다(`PropertyDesc::BindingDesc::_pSetBit`).
        StringBuilder<constant::buffer::kMax256> offset;
        if ( prop._bIsBitField == SW_TRUE || prop._bIsAccessor == SW_TRUE )
            offset.append( "0u" );
        else
            offset.appendFormat( "offsetof( Self, %# )", prop._memberName );
        const string                             tail = CodeEmit::cellList( {
            { metadata, "nullptr"},
            {container, "nullptr"},
            {  binding, "nullptr"},
        } );
        StringBuilder<constant::buffer::kMax512> row;
        row.appendFormat( "{ %#, %#, %#%#%# },", CodeEmit::quoted( prop._name ), CodeEmit::quoted( _session._typeNameMap.normalize( prop._typeName ) ), offset.view(),
                          tail.empty() ? "" : ", ", tail );
        return row.toString();
    }
} // namespace sw
