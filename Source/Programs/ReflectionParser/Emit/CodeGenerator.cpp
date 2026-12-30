#include "pch.h"

#include "Programs/ReflectionParser/Emit/CodeGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Emit/LayoutSchemaGenerator.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct CodeGeneratorInternal
        {
            // 생성 코드의 공통 머리다. Foundation 몫은 늘, Engine 몫(고정 배치 · 서술자 바탕)은 Engine 이상에서 짓는 산출물만 넣는다. 월드의 헤더는 컴포넌트가 있는 산출물만 넣는다.
            static constexpr const utf8* kFoundationIncludeLine = "#include \"Foundation/Reflection/GeneratedCodeFoundationIncludes.h\"\n";
            static constexpr const utf8* kEngineIncludeLine     = "#include \"Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h\"\n";

            /** @brief 인자 타입의 변환 표(`ReflectTypeOpsOf<T>::kOps`) 주소 식입니다. 인자 · 반환 타입이 같은 철자를 씁니다(호출기의 `args.get<T>` 와도). */
            static string makeTypeOpsExpr( const string& normalizedType )
            {
                StringBuilder<constant::buffer::kMax1024> b;
                b.appendFormat( "&::sw::ReflectTypeOpsOf<%#>::kOps", normalizedType );
                return b.toString();
            }

            /**
             * @brief 인자 서술자 표 `static constexpr FunctionParameterDesc <tableName>[]` 를 씁니다 — 이름 · 정규 타입 · 기본 인자 글 · 변환 표 · 타입 핸들 대상 · 평가한 기본값.
             * @param bWithTypeOps 이벤트는 변환 표를 `EventInfo::setOps` 가 템플릿 인자에서 채우므로 nullptr 를 씁니다.
             * @return 표를 썼으면 그 이름, 인자가 없으면 "nullptr".
             */
            static string emitParameterTable( CodeEmit& emit, const string& tableName, const vector<ParsedParameterInfo>& listParameter, const ParserSession& session,
                                              const bool bWithTypeOps )
            {
                if ( listParameter.empty() )
                    return string( "nullptr" );
                emit.linef( "static constexpr FunctionParameterDesc %#[] =", tableName );
                emit.line( "{" );
                emit.push();
                for ( const ParsedParameterInfo& parameter : listParameter )
                {
                    const string typeName = session._typeNameMap.normalize( parameter._typeName );
                    const string typeOps  = bWithTypeOps ? makeTypeOpsExpr( typeName ) : string( "nullptr" );
                    // 기본 인자가 없으면 값 칸은 nullptr 다 — 빈 글은 "그 형식의 기본 생성" 이라 둘을 가른다.
                    const string defaultArgument = parameter._defaultValue.empty() ? string( "nullptr" ) : CodeEmit::quoted( parameter._defaultArgument );
                    emit.linef( "{ %#, %#, %#, %#, %#, %# },", CodeEmit::quoted( parameter._name ), CodeEmit::quoted( typeName ), CodeEmit::quoted( parameter._defaultValue ), typeOps,
                                CodeEmit::quotedOrNull( parameter._handleTargetTypeName ), defaultArgument );
                }
                emit.pop();
                emit.line( "};" );
                return tableName;
            }

            /**
             * @brief 런타임 동적 함수 호출(Invoker)을 위한 인자 추출 구문 `args.get<T>(0), args.get<T>(1)...`을 생성합니다.
             */
            static string makeInvokerCallArgs( const vector<ParsedParameterInfo>& listParameter, const ParserSession& session )
            {
                StringBuilder<constant::buffer::kMax1024> b;
                for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
                {
                    if ( paramIndex > 0 )
                        b.append( ", " );
                    // 타입 핸들 인자는 썽크가 앞에서 확인해 만든 지역 변수(`emitMethodInvoker`)다.
                    if ( listParameter[paramIndex]._handleTargetTypeName.empty() == false )
                        b.appendFormat( "typedArg%#", static_cast<uint32>( paramIndex ) );
                    else if ( listParameter[paramIndex]._bTextView )
                        b.appendFormat( "::sw::ReflectTypeOpsOf<::sw::string_view>::read( args.get( %# ) )", static_cast<uint32>( paramIndex ) ); // 인자 변환이 담은 string 을 가리킨다
                    else
                        b.appendFormat( "args.get<%#>( %# )", session._typeNameMap.normalize( listParameter[paramIndex]._typeName ), static_cast<uint32>( paramIndex ) );
                }
                return b.toString();
            }

            /** @brief 등록할 옛 이름들입니다 — 빈 이름과 지금 이름(@p canonical)은 뺍니다. */
            static vector<string> makeAliasList( const vector<string>& listAlias, const string& canonical )
            {
                vector<string> listResult;
                for ( const string& alias : listAlias )
                {
                    if ( alias.empty() == false && alias != canonical )
                        listResult.push_back( alias );
                }
                return listResult;
            }

            /** @brief 메서드 표의 줄이 모두 개발 구성에만 드는지입니다 — 그러면 표와 서술자 조각을 통째로 감쌉니다. */
            static bool isDevOnlyMethodTable( const ParsedTypeInfo& typeInfo )
            {
                return ContainerUtil::containsIf( typeInfo._listMethod, []( const ParsedFunctionInfo& method )
                { return method.isDevOnlyRow() == false; } ) == false;
            }

            /** @brief 서술자에 잇는 조각 `.<함수>( <인자> )` 입니다(`TypeDesc::with<칸>`). */
            static string makeCall( const utf8* pFunction, const string_view argument )
            {
                StringBuilder<constant::buffer::kMax256> b;
                b.appendFormat( ".%#( %# )", pFunction, argument );
                return b.toString();
            }

            /**
             * @brief 서술자 공급자 특수화(`DescProvider<열쇠>`)의 열쇠입니다. 보통 정규 이름이고, 숨은 중첩 형식이면 `DescProviderKey_<ID>` 를 @p outKeyDeclaration 의 전방 선언과 함께 돌려줍니다.
             * @details 이름공간 범위의 특수화 머리 · 등록 변수는 바깥 형식의 friend 가 아니라 private 이름을 쓰면 C++17 에서 접근 오류다. 열쇠 구조체로 특수화하면 숨은 이름은
             *          구조체면 `DescProvider` 본문 안(바깥 형식의 `REFLECT_BODY()` 가 주는 template friend)에서, 열거면 `HiddenEnumReveal` 명시적 인스턴스화에서만 쓰인다.
             *          @p bEnum 이면 열쇠에 `revealHiddenEnum` friend 를 선언한다.
             */
            static string makeDescProviderKey( const bool bHidden, const bool bEnum, const string& typeIdentifier, const string& fullyQualifiedName, string& outKeyDeclaration )
            {
                outKeyDeclaration.clear();
                if ( bHidden == false )
                    return fullyQualifiedName;
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "\t// %# 는 숨은 중첩 형식이다 — 특수화 열쇠로 이름을 대신한다\n\tstruct ", fullyQualifiedName );
                const uint32 keyStart = builder.size();
                builder.appendFormat( "DescProviderKey_%#", typeIdentifier );
                const uint32 keyLength = builder.size() - keyStart;
                if ( bEnum )
                    builder.appendFormat( "\n\t{\n\t\tfriend constexpr auto revealHiddenEnum( DescProviderKey_%# );\n\t};\n", typeIdentifier );
                else
                    builder.append( ";\n" );
                // 열쇠 이름은 선언 글 안의 한 토막이다 — 버퍼가 다 자란 뒤에 잘라 낸다.
                outKeyDeclaration = builder.toString();
                return string( builder.view().substr( keyStart, keyLength ) );
            }

            /** @brief 이름 또는 정규 이름으로 enumerator 를 찾습니다. */
            static const ParsedEnumeratorInfo* findEnumerator( const ParsedEnumInfo& enumInfo, string_view enumeratorText )
            {
                if ( enumeratorText.empty() )
                    return nullptr;
                const string_view leaf = TypeSpelling::getScopeLeaf( enumeratorText );
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    if ( en._name == enumeratorText || en._name == leaf )
                        return &en;
                }
                return nullptr;
            }

            /** @brief 에디터 메타데이터 한 묶음을 개발 전용 단위의 줄(`EditorMetadataRowTable::Row`)들로 더합니다. @p nameExpr 은 대상의 이름 글(타입 · 열거형 자신이면 `nullptr`)입니다. */
            static void appendEditorRows( vector<string>& outListRow, const utf8* pTarget, const string& nameExpr, const AnnotationOutput& output )
            {
                const auto append = [&outListRow]( const string_view row )
                { outListRow.push_back( string( row ) ); };
                for ( const auto& [field, text] : output._listText )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %#, %# },", pTarget, output._pFieldEnum, field, nameExpr, CodeEmit::quoted( text ) );
                    append( row.view() );
                }
                for ( const string& flag : output._listFlag )
                {
                    StringBuilder<constant::buffer::kMax256> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %# },", pTarget, output._pFieldEnum, flag, nameExpr );
                    append( row.view() );
                }
                for ( const auto& [key, value] : output._listCustomMeta )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::Meta, %#, %#, %# },", pTarget, output._pFieldEnum, nameExpr, CodeEmit::quoted( value ), CodeEmit::quoted( key ) );
                    append( row.view() );
                }
                for ( const auto& [field, number] : output._listNumber )
                {
                    StringBuilder<constant::buffer::kMax256> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %#, nullptr, nullptr, %# },", pTarget, output._pFieldEnum, field, nameExpr, CodeEmit::floatLiteral( number ) );
                    append( row.view() );
                }
            }

            /** @brief 에디터 메타데이터 줄 표와 정적 등록(@p pType 는 `Type` · `Enum`)을 출력합니다. 줄이 없으면 아무것도 쓰지 않고 false 입니다. */
            static bool emitEditorRowTable( CodeEmit& emit, const string& fullyQualifiedName, const utf8* pType, const vector<string>& listRow )
            {
                if ( listRow.empty() )
                    return false;
                const string id = CodeGenerator::sanitizeIdentifier( fullyQualifiedName );
                emit.linef( "// ── %#", fullyQualifiedName );
                emit.linef( "static constexpr Row kArrRow_%#[] =", id );
                emit.line( "{" );
                emit.push();
                for ( const string& row : listRow )
                {
                    emit.line( row );
                }
                emit.pop();
                emit.line( "};" );
                emit.linef( "static const ::sw::%#EditorMetadataSource    s_%#_editorMetadata{ { %#, kArrRow_%#, %#u } };", pType, id, CodeEmit::quoted( fullyQualifiedName ), id,
                            static_cast<uint32>( listRow.size() ) );
                emit.linef( "static const ::sw::%#EditorMetadataAutoRegister s_%#_editorMetadataAutoRegister{ &s_%#_editorMetadata };", pType, id, id );
                emit.blank();
                return true;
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

            /** @brief 리플렉션 타입이 없는 입력의 산출물 글입니다(.gen.cpp · .cpp.gen.inl 공통). */
            static string makeNoTypesText( const string& sourceFilePath )
            {
                CodeEmitBuffer buffer;
                buffer.appendFormat( "// No reflected types found in %#\n", sourceFilePath );
                return buffer.toString();
            }
        };
    } // namespace

    CodeGenerator::CodeGenerator( const ParsedHeader& header, const LayoutSchemaGenerator& layoutSchema, string sourceFilePath, string outputFilePath, const ParserSession& session,
                                  string moduleName )
        : _header{ header }
        , _layoutSchema{ layoutSchema }
        , _session{ session }
        , _sourceFilePath{ std::move( sourceFilePath ) }
        , _outputFilePath{ std::move( outputFilePath ) }
        , _moduleName{ std::move( moduleName ) }
    {
    }

    string CodeGenerator::makeSourceText() const
    {
        if ( _header._listType.empty() && _header._listEnum.empty() )
            return CodeGeneratorInternal::makeNoTypesText( _sourceFilePath );

        CodeEmitBuffer buffer;
        emitFileHeader( buffer );
        emitRegistrationBody( buffer );
        return buffer.toString();
    }

    string CodeGenerator::makeInlineText() const
    {
        if ( _header._listType.empty() && _header._listEnum.empty() )
            return CodeGeneratorInternal::makeNoTypesText( _sourceFilePath );

        CodeEmitBuffer buffer;
        // 원본을 include 하지 않는다. 이 파일은 원본(.cpp)의 끝에서 그 .cpp 안으로 들어간다.
        buffer.appendFormat( "%#\n// Source: %#\n// Include this file at the end of the source, at global scope.\n\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        // 파서가 그 .cpp 를 다시 읽을 때 지난 생성 글을 보지 않게 한다. 지운 형식을 가리키는 옛 등록 코드가 파싱을 깨뜨린다.
        buffer.appendFormat( "%#\n", emitdirective::kIfndefParser );
        // 열거만 있으면 선언 헤더 셋으로 족하다(`DescProvider` 선언까지 — 원본이 `ReflectionEnumMacros.h` 만 봐도 선다). 형식이 있어도 Engine 아래 층(`--below-engine`)은
        // Foundation 몫만 넣는다 — Engine 헤더는 층 가드에 걸린다.
        if ( _header._listType.empty() )
        {
            buffer.append( "#include \"Foundation/Reflection/DescAutoRegister.h\"\n#include \"Foundation/Reflection/ReflectionMacros.h\"\n#include \"Foundation/Reflection/TypeDesc.h\"\n" );
        }
        else
        {
            buffer.append( CodeGeneratorInternal::kFoundationIncludeLine );
            if ( _session._bBelowEngine == false )
                buffer.append( CodeGeneratorInternal::kEngineIncludeLine );
        }
        buffer.append( "\n" );
        emitRegistrationBody( buffer );
        // 에디터 메타데이터는 헤더 입력이면 따로 짓는 개발 전용 단위다. 여기서는 따로 지을 수 없어 배포 구성에서 전처리로 뺀다.
        buffer.appendFormat( "%#\n", emitdirective::kIfNotShipping );
        emitEditorMetadata( buffer );
        buffer.appendFormat( "#endif // !defined( SW_SHIPPING )\n%#\n", emitdirective::kEndif );
        return buffer.toString();
    }

    void CodeGenerator::emitRegistrationBody( CodeEmitBuffer& buffer ) const
    {
        // 컴포넌트 생성 함수(`GameObject::addComponentForReflection`)가 있는 산출물만 월드의 헤더를 넣는다 — 아래 층 .cpp 의 형식은 컴포넌트일 수 없어 층 가드에 걸리지 않는다.
        const bool bComponentFactory = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo.needsComponentFactory(); } );
        if ( bComponentFactory )
            buffer.append( "#include \"Engine/World/Object/GameObject/GameObject.h\"\n\n" );
        // 타입 핸들 인자의 확인(`ComponentHandleArgument`)은 씬 매니저를 보므로, 그런 인자가 있는 산출물만 그 헤더를 넣는다(모든 .gen.cpp 가 매니저를 끌어오지 않는다).
        if ( hasHandleArgument() )
            buffer.append( "#include \"Engine/World/Object/GameObject/ComponentHandleArgument.h\"\n\n" );
        // 일괄 틱 등록도 같은 규칙이다 — 그런 타입이 있는 산출물만 레지스트리 헤더를 넣는다.
        const bool bTickBatch = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo.needsTickRegistration(); } );
        if ( bTickBatch )
            buffer.append( "#include \"Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h\"\n\n" );
        // 값 형식의 상태 코덱을 묶는 칸이 있는 산출물만 `StateIO.h` 를 넣는다(공통 머리는 끌지 않는다).
        if ( hasStateValueProperty() )
            buffer.append( "#include \"Engine/Data/Serialization/Serializer/StateIO.h\"\n\n" );
        // 값 형식의 함수 표(`REFLECT( Value )`)도 그런 타입이 있는 산출물만 넣는다.
        const bool bValueType = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo._bValue; } );
        if ( bValueType )
            buffer.append( "#include \"Foundation/Reflection/ReflectValueOps.h\"\n\n" );
        // 개발 메서드 표(`FUNCTION( TestCallable )`)가 있는 산출물만 서명 키 틀을 넣는다.
        const bool bDevMethod = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo._listDevMethod.empty() == false; } );
        if ( bDevMethod )
        {
            buffer.appendFormat( "%#\n", emitdirective::kIfNotShipping );
            buffer.append( "#include \"Foundation/Reflection/DevMethodSignature.h\"\n" );
            buffer.appendFormat( "%#\n\n", emitdirective::kEndif );
        }
        buffer.append( emitdirective::kGeneratedNsOpen );
        for ( size_t typeIndex = 0; typeIndex < _header._listType.size(); ++typeIndex )
        {
            emitTypeAutoRegister( buffer, _header._listType[typeIndex], typeIndex );
            emitTickBatchRegistration( buffer, _header._listType[typeIndex] );
        }
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            emitEnumAutoRegister( buffer, enumInfo );
        }
        buffer.append( emitdirective::kGeneratedNsClose );
    }

    bool CodeGenerator::hasHandleArgument() const
    {
        for ( const ParsedTypeInfo& typeInfo : _header._listType )
        {
            for ( const ParsedFunctionInfo& method : typeInfo._listMethod )
            {
                for ( const ParsedParameterInfo& parameter : method._listParameter )
                {
                    if ( parameter._handleTargetTypeName.empty() == false )
                        return true;
                }
            }
        }
        return false;
    }

    bool CodeGenerator::needsStateValue( const ParsedPropertyInfo& prop ) const
    {
        // 상태 형식 안쪽 구조체의 칸은 `RuntimeState` 표시 없이 NoSave 만 빼고 실린다(`StateIO.cpp` 의 `isCarried`) — 묶는 규칙도 같아야 안쪽 `Countdown` 칸이 코덱을 받는다.
        // 상태 코덱(`StateIO`)은 Engine 이다 — 그 아래 층 산출물은 묶지 않는다.
        const bool bNotCarried = _session._bBelowEngine || prop._bNoSave || prop._bIsBitField == SW_TRUE || prop._bIsAccessor == SW_TRUE;
        if ( bNotCarried )
            return false;
        return _session._typeNameMap.findTraits( prop.getLeafTypeName() ) == nullptr;
    }

    bool CodeGenerator::hasStateValueProperty() const
    {
        return ContainerUtil::containsIf( _header._listType, [this]( const ParsedTypeInfo& typeInfo )
        { return ContainerUtil::containsIf( typeInfo._listProperty, [this]( const ParsedPropertyInfo& prop )
          { return needsStateValue( prop ); } ); } );
    }

    void CodeGenerator::emitFileHeader( CodeEmitBuffer& outBuffer ) const
    {
        outBuffer.appendFormat( "%#\n// Source: %#\n\n#include \"pch.h\"\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        outBuffer.append( CodeGeneratorInternal::kFoundationIncludeLine );
        outBuffer.append( CodeGeneratorInternal::kEngineIncludeLine );
        outBuffer.appendFormat( "#include \"%#\"\n", _sourceFilePath );
    }

    void CodeGenerator::emitMethodInvoker( CodeEmit& emit, const ParsedTypeInfo& typeInfo,
                                           const ParsedFunctionInfo& method, const string& callArgs ) const
    {
        // 표 칸에 들어가는 상태 없는 람다다 — 함수 포인터(`FunctionDesc::InvokeFunction`)로 바뀐다.
        emit.line( "[]( void* objPtr, const ::sw::TaskArgs& args ) -> ::sw::TaskValue" );
        emit.line( "{" );
        emit.push();
        if ( method._listParameter.empty() )
            emit.line( "(void)args;" );

        if ( method._bStatic != SW_FALSE )
        {
            emit.line( "(void)objPtr;" );
        }
        else
        {
            emit.line( "Self* self = static_cast<Self*>( objPtr );" );
            // 타입 핸들 인자는 이 컴포넌트의 씬에서 대상 타입을 확인해 만든다. 틀리면 확인 쪽이 오류를 남기고 메서드를 부르지 않는다(파서가 컴포넌트의 비정적 메서드만 받는다).
            for ( size_t paramIndex = 0; paramIndex < method._listParameter.size(); ++paramIndex )
            {
                const ParsedParameterInfo& parameter = method._listParameter[paramIndex];
                if ( parameter._handleTargetTypeName.empty() )
                    continue;
                emit.linef( "::%# typedArg%#{};", parameter._canonicalTypeName, static_cast<uint32>( paramIndex ) );
                emit.linef( "if ( ::sw::ComponentHandleArgument::cast( *self, args.get<::sw::ComponentHandle>( %# ), typedArg%#, %# ) == false )", static_cast<uint32>( paramIndex ),
                            static_cast<uint32>( paramIndex ), CodeEmit::quoted( TypeSpelling::joinScope( typeInfo._fullyQualifiedName, method._name ) ) );
                emit.line( "    return ::sw::TaskValue{};" );
            }
        }
        const utf8* const pCallee = method._bStatic != SW_FALSE ? "Self::" : "self->";
        if ( method._bReturnsVoid == SW_TRUE )
        {
            emit.linef( "%#%#(%#);", pCallee, method._name, callArgs );
            emit.line( "return ::sw::TaskValue{};" );
        }
        else if ( method._optionalValueTypeName.empty() == false )
        {
            // `optional<T>` 는 반사에 T 로 오른다 — 비면 빈 값이라 받는 쪽은 "값 없음" 으로 읽는다(언리얼 UFUNCTION 은 optional 을 못 돌려 bool 출력 인자를 따로 둔다).
            emit.linef( "const auto result = %#%#(%#);", pCallee, method._name, callArgs );
            emit.line( "return result.has_value() ? ::sw::TaskValue{ *result } : ::sw::TaskValue{};" );
        }
        else
        {
            emit.linef( "return ::sw::TaskValue{ %#%#(%#) };", pCallee, method._name, callArgs );
        }
        emit.pop();
        emit.line( "}," );
    }

    void CodeGenerator::emitMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        // 메서드는 상수 초기화되는 서술자 표 하나다(프로퍼티의 `kArrProperty` 와 같은 모양). 인자 표를 먼저 쓴다. 개발 명령의 줄은 개발 구성에만 들고, 모든 줄이 그러면 표 전체를 감싼다(빈 배열을 만들지 않는다).
        const bool bDevOnlyTable = CodeGeneratorInternal::isDevOnlyMethodTable( typeInfo );
        if ( bDevOnlyTable )
            emit.line( emitdirective::kIfNotShipping );
        vector<string> listParamTable;
        for ( size_t methodIndex = 0; methodIndex < typeInfo._listMethod.size(); ++methodIndex )
        {
            const ParsedFunctionInfo&               method = typeInfo._listMethod[methodIndex];
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kArrMethodParam%#", static_cast<uint32>( methodIndex ) );
            const bool bDevOnlyRow = method.isDevOnlyRow() && bDevOnlyTable == false;
            if ( bDevOnlyRow )
                emit.line( emitdirective::kIfNotShipping );
            listParamTable.push_back( CodeGeneratorInternal::emitParameterTable( emit, tableName.toString(), method._listParameter, _session, true ) );
            // 상수가 0 이면 "함수 상한 없음" 과 구별되지 않는다 — 컴파일에서 멈춘다.
            if ( method._maxCallsPerSecond._constantName.empty() == false )
                emit.linef( "static_assert( ( %# ) >= 1, \"MaxCallsPerSecond must be at least 1\" );", method._maxCallsPerSecond._constantName );
            if ( bDevOnlyRow )
                emit.line( emitdirective::kEndif );
        }
        emit.line( "static constexpr FunctionDesc kArrMethod[] =" );
        emit.line( "{" );
        emit.push();
        for ( size_t methodIndex = 0; methodIndex < typeInfo._listMethod.size(); ++methodIndex )
        {
            const ParsedFunctionInfo& method       = typeInfo._listMethod[methodIndex];
            const bool                bConstructor = method._bConstructor != SW_FALSE;
            const string              returnType   = method._optionalValueTypeName.empty() ? _session._typeNameMap.normalize( method._returnTypeName ) : method._optionalValueTypeName;
            // 파서가 더한 기본 생성자(거의 모든 타입)는 줄 전체가 같다 — 기본 생성할 수 있는지는 템플릿이 가른다(참조 멤버 · 기본 생성자 없는 기반은 등록에서 빠진다).
            if ( bConstructor && method._bSynthesized != SW_FALSE )
            {
                emit.linef( "FunctionDesc::defaultConstructor<Self>( %#, %# ),", CodeEmit::quoted( annotation::kCtorLookupName ), CodeEmit::quoted( returnType ) );
                continue;
            }
            const string lookupName = bConstructor ? makeCtorLookupName( method, _session ) : method._name;
            const string returnOps  = ( method._bReturnsVoid == SW_FALSE && bConstructor == false ) ? CodeGeneratorInternal::makeTypeOpsExpr( returnType ) : string( "nullptr" );
            const string callArgs   = CodeGeneratorInternal::makeInvokerCallArgs( method._listParameter, _session );

            const bool bDevOnlyRow = method.isDevOnlyRow() && bDevOnlyTable == false;
            if ( bDevOnlyRow )
                emit.line( emitdirective::kIfNotShipping );
            emit.line( "{" );
            emit.push();
            emit.linef( "%#, %#, %#, %#,", CodeEmit::quoted( bConstructor ? string( annotation::kCtorLookupName ) : method._name ), CodeEmit::quoted( lookupName ),
                        CodeEmit::quoted( returnType ), returnOps );
            emit.linef( "%#, %#u,", listParamTable[methodIndex], static_cast<uint32>( method._listParameter.size() ) );
            // 생성자 줄은 호출 칸이 비고 생성 칸(`_pConstruct`)을 쓴다 — 생성 TU 에는 placement new 한 줄만 남긴다(`Style/PlacementNew` 와 같은 모양).
            if ( bConstructor )
            {
                emit.line( "nullptr," );
                emit.linef( "[]( void* pObject, const ::sw::TaskArgs&%# ) { sw_placement_new( pObject ) Self(%#); },", method._listParameter.empty() ? "" : " args", callArgs );
            }
            else
            {
                emitMethodInvoker( emit, typeInfo, method, callArgs );
                emit.line( "nullptr," );
            }

            // 메타데이터와 선언 사실(생성자 · 정적 · const)이다. 아무것도 없으면 등록이 공유 기본값을 쓴다(`FunctionDesc::hasMetadata`).
            AnnotationOutput output = AnnotationOutput::collectRuntime( method );
            if ( bConstructor )
                output._listFlag.emplace_back( "Constructor" );
            if ( method._bStatic != SW_FALSE )
                output._listFlag.emplace_back( "Static" );
            if ( method._bConst != SW_FALSE )
                output._listFlag.emplace_back( "Const" );
            // 함수별 초당 상한 — 상수 이름이면 그 이름을 그대로 쓴다(생성 코드에서 보이지 않으면 컴파일 오류로 멈춘다, 조용히 0 이 되지 않게).
            StringBuilder<constant::buffer::kMax256> maxCalls;
            if ( method._maxCallsPerSecond._constantName.empty() )
                maxCalls.appendFormat( "%#u", method._maxCallsPerSecond._value );
            else
                maxCalls.appendFormat( "static_cast<::uint32>( %# )", method._maxCallsPerSecond._constantName );
            emit.linef( "{ %#, %#, %# },", CodeEmit::flagExpr( output._listFlag, "FunctionMetadataFlag" ), CodeEmit::enumeratorExpr( "sw::FunctionNetRole", ReflectionNameUtil::toString( method._netRole ) ),
                        maxCalls.view() );
            emit.pop();
            emit.line( "}," );
            if ( bDevOnlyRow )
                emit.line( emitdirective::kEndif );
        }
        emit.pop();
        emit.line( "};" );
        if ( bDevOnlyTable )
            emit.line( emitdirective::kEndif );
    }

    void CodeGenerator::emitDevMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        // 서명은 선언 한 곳에서 읽는다(`decltype( &Self::이름 )`, 계산하지 않는 식). 함수 주소를 상수 식에 쓰지 않고 캡처 없는 람다로 부른다 — 내보낸 클래스의 멤버 주소는 가져오는 DLL 에서 상수가 아닐 수 있다.
        // 비공개여도 이 등록기가 `REFLECT_BODY()` 의 friend 라 닿고, 람다 본문은 그 접근을 물려받는다.
        emit.line( emitdirective::kIfNotShipping );
        emit.line( "static constexpr TypeDesc::DevMethodDesc kArrDevMethod[] =" );
        emit.line( "{" );
        emit.push();
        for ( const ParsedFunctionInfo& method : typeInfo._listDevMethod )
        {
            const bool bStatic = method._bStatic != SW_FALSE;
            emit.linef( "{ %#, ::sw::DevMethodSignature<decltype( &Self::%# )>::kKey,", CodeEmit::quoted( method._name ), method._name );
            emit.push();
            // 잠금 분석은 부르는 쪽(테스트가 잠금을 쥔다)의 몫이라 호출 람다는 분석하지 않는다 — 잠금을 요구하는 비공개 함수(`SW_REQUIRES_LOCK`)도 이름으로 부를 수 있어야 한다.
            emit.line( "[]( void* pObject, void* const* ppArgument, void* pResult ) SW_NO_THREAD_SAFETY_ANALYSIS" );
            emit.line( "{" );
            emit.push();
            if ( bStatic )
                emit.line( "(void)pObject;" );
            emit.linef( "::sw::DevMethodSignature<decltype( &Self::%# )>::invoke( ppArgument, pResult, [%#]( auto&&... argument ) SW_NO_THREAD_SAFETY_ANALYSIS -> decltype( auto )", method._name,
                        bStatic ? "" : "pObject" );
            emit.linef( "{ return %#%#( std::forward<decltype( argument )>( argument )... ); } );", bStatic ? "Self::" : "static_cast<Self*>( pObject )->", method._name );
            emit.pop();
            emit.line( "} }," );
            emit.pop();
        }
        emit.pop();
        emit.line( "};" );
        emit.line( emitdirective::kEndif );
    }

    void CodeGenerator::emitEventList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        vector<string> listParamTable;
        for ( size_t eventIndex = 0; eventIndex < typeInfo._listEvent.size(); ++eventIndex )
        {
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kArrEventParam%#", static_cast<uint32>( eventIndex ) );
            listParamTable.push_back( CodeGeneratorInternal::emitParameterTable( emit, tableName.toString(), typeInfo._listEvent[eventIndex]._listParameter, _session, false ) );
        }
        emit.line( "static constexpr EventDesc kArrEvent[] =" );
        emit.line( "{" );
        emit.push();
        for ( size_t eventIndex = 0; eventIndex < typeInfo._listEvent.size(); ++eventIndex )
        {
            const ParsedTypeInfo::EventInfo& event = typeInfo._listEvent[eventIndex];
            // 묶기 · 부르기 · 인자 변환 표는 필드 타입(`MulticastDelegate<void( Args... )>`)에서 템플릿이 만든다. 이벤트가 받는 애노테이션은 표시 메타뿐이라(개발 전용 단위) 런타임 칸이 없다.
            emit.linef( "{ %#, offsetof( Self, %# ), %#, %#u, &::sw::ReflectEventOpsOf<decltype( Self::%# )>::kOps },", CodeEmit::quoted( event._annotation._name ), event._memberName,
                        listParamTable[eventIndex], static_cast<uint32>( event._listParameter.size() ), event._memberName );
        }
        emit.pop();
        emit.line( "};" );
    }

    void CodeGenerator::emitTypeAutoRegister( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo, const size_t typeIndex ) const
    {
        const string typeIdentifier = sanitizeIdentifier( typeInfo._fullyQualifiedName );
        string       keyDeclaration;
        const string descProviderKey = CodeGeneratorInternal::makeDescProviderKey( typeInfo._bHidden == SW_TRUE, false, typeIdentifier, typeInfo._fullyQualifiedName, keyDeclaration );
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

        // 개발 명령 · 감시 값(`FUNCTION( DevCommand | Watch | WallWatch )` · `PROPERTY( Watch )`)은 개발 도구가 형식 이름으로 인스턴스를 찾는다. 컴포넌트가 아니면 이름이 형식 이름과 같은 서브시스템이어야 한다.
        const bool bHasDevEntry = ContainerUtil::containsIf( typeInfo._listMethod, []( const ParsedFunctionInfo& method )
        { return method.hasDevCommandName() || method.isWatch(); } ) ||
                                  ContainerUtil::containsIf( typeInfo._listProperty, []( const ParsedPropertyInfo& prop )
        { return prop._watch.empty() == false; } );
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            if ( prop._watch.empty() )
                continue;
            if ( prop._tooltip.empty() )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: PROPERTY( Watch ) needs a Tooltip - it is the help line\" );", typeInfo._name, prop._memberName );
            // 감시 값은 수 하나다(bool 은 0/1). 열거 · 글 · 컨테이너는 아직 읽지 않는다 — 그런 값은 FUNCTION( Watch ) 로 둔다.
            if ( prop._bIsAccessor == SW_TRUE || prop._container._bIsContainer == SW_TRUE )
            {
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: PROPERTY( Watch ) goes on a number or bool field\" );", typeInfo._name, prop._memberName );
            }
            else
            {
                emit.linef( "static_assert( std::is_arithmetic_v<decltype( Self::%# )>, \"%#::%#: PROPERTY( Watch ) goes on a number or bool field\" );", prop._memberName,
                            typeInfo._name, prop._memberName );
            }
        }
        for ( const ParsedFunctionInfo& method : typeInfo._listMethod )
        {
            const bool bDevEntry = method.hasDevCommandName() || method.isWatch(); // 이름 없는 개발 명령은 `exec` 가 오브젝트 이름으로 찾아 도움말 줄도 형식 조건도 없다
            if ( bDevEntry && method._tooltip.empty() )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( DevCommand | Watch ) needs a Tooltip - it is the help line\" );", typeInfo._name, method._name );
            // 감시 값의 인자는 단계의 `key` 하나다(글에서 바꾼다). 값을 못 내면 `optional` 로 비운다 — 오류 형식이 있는 `expected` 는 감시 값이 읽을 꼴이 아니다.
            const bool bBadWatchSignature = method._bReturnsVoid == SW_TRUE || method._listParameter.size() > 1 || method._bReturnsExpected == SW_TRUE;
            if ( method.isWatch() && bBadWatchSignature )
            {
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( Watch ) returns a number, bool, enum, text or optional of one and takes at most the key\" );",
                            typeInfo._name, method._name );
            }
            // 개발 명령의 실패 까닭은 `expected<void>` 의 오류 글이다. 값을 함께 내는 `expected<T>` 는 장치가 읽지 않아 실패가 성공으로 보인다.
            const bool bReturnsExpectedValue = method._bReturnsExpected == SW_TRUE && method._bReturnsExpectedVoid == SW_FALSE;
            if ( method._devCommand.has_value() && bReturnsExpectedValue )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( DevCommand ) returns expected<void> to carry the failure reason\" );", typeInfo._name, method._name );
            // 감시 값의 시계는 하나다 — 둘을 적으면 한 이름이 조용히 버려지고 `WaitUntil` 의 시한 규칙이 틀린다.
            if ( method._watch.empty() == false && method._wallWatch.empty() == false )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( Watch, WallWatch ) - a watch follows one clock, keep one\" );", typeInfo._name, method._name );
        }
        if ( bHasDevEntry && typeInfo._bComponent == SW_FALSE )
        {
            emit.linef( "static_assert( std::is_base_of_v<::sw::Subsystem, Self>, \"%#: FUNCTION( DevCommand | Watch ) and PROPERTY( Watch ) need a Component or a Subsystem\" );", typeInfo._name );
            emit.linef( "static_assert( ::sw::string_view( Self::kSubsystemName ) == %#,\"%#::kSubsystemName must equal its type name - dev tools find the subsystem by that name\" );",
                        CodeEmit::quoted( typeInfo._name ), typeInfo._name );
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
            listPart.push_back( CodeGeneratorInternal::makeCall( "withFlags", CodeEmit::flagExpr( listFlag, "TypeDescFlag" ) ) );
        // 타입의 저장 판(`REFLECT( Version = … )`) — 상수 이름이면 그 이름을 그대로 쓴다(값은 컴파일러가 푼다)
        const string& versionName = typeInfo._version._constantName;
        if ( versionName.empty() == false || typeInfo._version._value != 0 )
        {
            StringBuilder<constant::buffer::kMax256> version;
            if ( versionName.empty() == false )
                version.appendFormat( "static_cast<::uint32>( %# )", versionName );
            else
                version.appendFormat( "%#u", typeInfo._version._value );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withVersion", version.view() ) );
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
            listPart.push_back( CodeGeneratorInternal::makeCall( "withInterfaces", "kArrInterface" ) );
        }
        // 컴포넌트 생성 함수는 타입 줄의 칸이다(언리얼 `UClass` 의 생성자 칸과 같은 자리). 이름으로 만드는 길은 이 칸만 본다.
        // 람다로 감싼다 — 내보낸 클래스(`GameObject`)의 함수 주소를 상수 식에 바로 쓰면 가져오는 DLL 에서 상수가 아닐 수 있다.
        if ( typeInfo.needsComponentFactory() )
        {
            listPart.push_back( CodeGeneratorInternal::makeCall( "withAddComponent",
                                                                 "[]( void* pOwner ) -> void* { return ::sw::GameObject::addComponentForReflection<Self>( pOwner ); }" ) );
        }
        // 읽기 검사(`ReadValidate`)는 배포에서도 돌고 고정 배치 코덱이 같은 함수를 부른다. 에디터 데이터 검증은 개발 모듈의 `DataValidator` 등록이라 생성 코드에 없다.
        if ( typeInfo._readValidate.empty() == false )
        {
            emit.linef( "static constexpr ::sw::ReflectValidateFunction kReadValidate = %#;", makeValidateLambda( typeInfo._readValidate ) );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withReadValidate", "kReadValidate" ) );
        }
        // 값 하나로 싣는 형식은 함수 표를 잇는다. 표가 있는 형식은 런타임이 구조체로 풀지 않는다(`TypeInfo::isStruct`).
        if ( typeInfo._bValue )
            listPart.push_back( CodeGeneratorInternal::makeCall( "withValueOps", "&::sw::ReflectValueOpsOf<Self>::kOps" ) );
        const auto addTextTable = [&emit, &listPart]( const utf8* pTableName, const utf8* pWith, const vector<string>& listText )
        {
            if ( listText.empty() )
                return;
            emit.textTable( pTableName, listText );
            listPart.push_back( CodeGeneratorInternal::makeCall( pWith, pTableName ) );
        };
        addTextTable( "kRemovedFieldNames", "withRemovedFieldNames", typeInfo._listRemovedProperty );
        addTextTable( "kArrTypeAlias", "withAliases", CodeGeneratorInternal::makeAliasList( typeInfo._listAlias, typeInfo._fullyQualifiedName ) );
        addTextTable( "kRetiredTypeNames", "withRetiredTypeNames", typeInfo._listRemovedType );

        emitPropertyTable( emit, typeInfo );
        if ( typeInfo._listProperty.empty() == false )
            listPart.push_back( CodeGeneratorInternal::makeCall( "withProperties", "kArrProperty" ) );
        // 개발 구성 칸 표는 배포에 없다. 사슬 끝은 늘 `withLayoutSchema` 라 가운데 줄을 갈라도 된다.
        if ( typeInfo._listDevProperty.empty() == false )
        {
            listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withDevProperties", "kArrDevProperty" ) );
            listPart.push_back( emitdirective::kEndif );
        }
        if ( typeInfo._listEvent.empty() == false )
        {
            emitEventList( emit, typeInfo );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withEvents", "kArrEvent" ) );
        }
        if ( typeInfo._listMethod.empty() == false )
        {
            emitMethodList( emit, typeInfo );
            const bool bDevOnlyTable = CodeGeneratorInternal::isDevOnlyMethodTable( typeInfo );
            if ( bDevOnlyTable )
                listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withMethods", "kArrMethod" ) );
            if ( bDevOnlyTable )
                listPart.push_back( emitdirective::kEndif );
        }
        // 개발 메서드 표도 개발 구성에만 든다(칸 표와 같은 자리). 사슬 끝은 늘 `withLayoutSchema` 다.
        if ( typeInfo._listDevMethod.empty() == false )
        {
            emitDevMethodList( emit, typeInfo );
            listPart.push_back( emitdirective::kIfNotShipping );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withDevMethods", "kArrDevMethod" ) );
            listPart.push_back( emitdirective::kEndif );
        }
        // 고정 배치 스키마(`LayoutSchema`)는 Engine 직렬화라 그 아래 층 형식에는 없다(`LayoutSerializer::findSchema` 가 이름을 대고 거절한다).
        if ( _session._bBelowEngine == false )
            _layoutSchema.emitRegistration( emit, typeIndex );
        listPart.push_back( CodeGeneratorInternal::makeCall( "withLayoutSchema", _session._bBelowEngine ? "nullptr" : "&s_layoutSchema" ) );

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

    void CodeGenerator::emitTickBatchRegistration( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo ) const
    {
        // 등록 줄 모양은 틱 런타임(5-3)이 정한 `SW_REGISTER_TICK_TYPE( 타입, 모드 )` 하나다 — 손 등록과 같은 줄. 모드를 적지 않은 형식은 `TickBatchOf::makeDeclaredTickEntry` 줄이고,
        // 틱 함수를 직접 선언했는지는 그 줄이 컴파일에서 정한다(생성기는 메서드 이름 · 인자 수를 보지 않는다).
        if ( typeInfo.needsTickRegistration() == false )
            return;
        CodeEmit emit( outBuffer );
        emit.push( 1 );
        const string id = sanitizeIdentifier( typeInfo._fullyQualifiedName );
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

    void CodeGenerator::emitEnumAutoRegister( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const
    {
        const string typeIdentifier = sanitizeIdentifier( enumInfo._fullyQualifiedName );

        const ParsedEnumeratorInfo* pInvalidEn = CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._invalidEnumerator );
        const ParsedEnumeratorInfo* pCountEn   = CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._countEnumerator );

        // 열거형마다 맵 초기화를 펼치지 않고 항목 표(이름 · 값 배열) 하나만 낸다. 이름 표 · 값 표 · 인덱스 목록은 런타임이 이 표에서 짓는다(`EnumInfo::createFromDesc`).
        // 값은 숫자로 박지 않고 컴파일러가 계산하게 한다. libclang 의 값은 부호 있는 64 비트라 `uint8` 의 0x80 이 -128 로 적혔고,
        // 런타임은 그것을 128 로 읽어 이름을 잃었다(`EnumInfo::readValueFromMemory`). 열거자 자체를 넓히면 밑바탕 타입의 부호를 따른다.
        // 인덱스 목록도 그 값으로 지으므로 libclang 의 값과 대조하는 `static_assert` 가 필요 없다.
        CodeEmitBuffer tableBuffer;
        CodeEmit       tableEmit( tableBuffer );
        tableEmit.push( 3 );
        const auto emitTable = [&tableEmit]( const utf8* pTableName, const auto& emitRows )
        {
            tableEmit.linef( "static constexpr ::sw::NamedValue<int64> %#[] = {", pTableName );
            tableEmit.push();
            emitRows();
            tableEmit.pop();
            tableEmit.line( "};" );
        };
        if ( enumInfo._listEnumerator.empty() == false )
        {
            emitTable( "kArrEntry", [&]
            {
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( en._name ), en._name );
                }
            } );
        }

        // 옛 열거자 이름(이름 변경 · 지운 열거자의 대체)은 지금 이름과 따로 둔다. 읽기는 지금 이름에 없을 때만 이 표를 본다. 대상은 `AstVisitor` 가 이미 확인했다.
        const bool bHasRedirect = enumInfo._listValueAlias.empty() == false;
        if ( bHasRedirect )
        {
            emitTable( "kArrRedirect", [&]
            {
                for ( const auto& [oldName, targetName] : enumInfo._listValueAlias )
                {
                    const ParsedEnumeratorInfo* pTarget = CodeGeneratorInternal::findEnumerator( enumInfo, targetName );
                    tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( oldName ), pTarget->_name );
                }
            } );
        }

        // 열거자 고정 글(`ENUMERATOR( Text = … )`)은 글 → 값 표로 낸다. 모두 적었는지 · 겹치지 않는지는 `DeclarationValidator::validateEnumeratorTexts` 가 이미 봤다.
        const bool bHasText = ContainerUtil::containsIf( enumInfo._listEnumerator, []( const ParsedEnumeratorInfo& en )
        { return en._text.empty() == false; } );
        if ( bHasText )
        {
            emitTable( "kArrText", [&]()
            {
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    if ( en._text.empty() == false )
                        tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( en._text ), en._name );
                }
            } );
        }

        StringBuilder<constant::buffer::kMax64> aliases;
        const vector<string>                    listAlias = CodeGeneratorInternal::makeAliasList( enumInfo._listAlias, enumInfo._fullyQualifiedName );
        if ( listAlias.empty() == false )
        {
            tableEmit.textTable( "kArrEnumAlias", listAlias );
            aliases.appendFormat( ", kArrEnumAlias, %#u", static_cast<uint32>( listAlias.size() ) );
        }
        // `_listText` · `_data` 는 별칭 칸 뒤의 칸이다. 앞 칸이 비어도 자리를 채워야 닿는다.
        const bool bHasData       = enumInfo._dataTypeName.empty() == false;
        const bool bHasTailColumn = bHasText || bHasData;
        if ( bHasTailColumn && listAlias.empty() )
            aliases.append( ", nullptr, 0" );
        if ( bHasTailColumn )
            aliases.append( bHasText ? ", kArrText" : ", {}" );
        if ( bHasData )
            aliases.append( ", ::sw::EnumDataDesc::of( kArrData )" );

        // 열거형의 커스텀 메타는 에디터 메타데이터다 — 개발 전용 단위가 낸다(`makeEditorMetadataText`).
        string       keyDeclaration;
        const string descProviderKey = CodeGeneratorInternal::makeDescProviderKey( enumInfo._bHidden == SW_TRUE, true, typeIdentifier, enumInfo._fullyQualifiedName, keyDeclaration );
        outBuffer.append( keyDeclaration );
        // 숨은 열거는 등록기 본문이 이름을 쓸 수 없다. 바깥 형식의 friend 를 요구하지 않고 명시적 인스턴스화로 형식을 받아 온다(`HiddenEnumReveal`).
        StringBuilder<constant::buffer::kMax512> typeText;
        if ( enumInfo._bHidden == SW_TRUE )
        {
            outBuffer.appendFormat( "\ttemplate struct HiddenEnumReveal<%#, ::%#>;\n", descProviderKey, enumInfo._fullyQualifiedName );
            typeText.appendFormat( "typename decltype( revealHiddenEnum( %#{} ) )::Type", descProviderKey );
        }
        else
        {
            typeText.appendFormat( "::%#", enumInfo._fullyQualifiedName );
        }
        outBuffer.appendFormat( "\t// ── %#\n\ttemplate <>\n\tstruct DescProvider<%#>\n\t{\n\t\tstatic const ::sw::EnumInfoDesc& getDesc()\n\t\t{\n\t\t\tusing E = %#;\n%#",
                                enumInfo._fullyQualifiedName, descProviderKey, typeText.view(), tableBuffer.view() );
        emitEnumDataTable( outBuffer, enumInfo );
        outBuffer.appendFormat( "\t\t\tstatic constexpr ::sw::EnumInfoDesc kEnum{ \"%#\", \"%#\", \"%#\", %#, %#, %#, %#, %#, sizeof( E ), std::is_signed_v<std::underlying_type_t<E>>%# };\n",
                                enumInfo._name, enumInfo._fullyQualifiedName, _moduleName, enumInfo._listEnumerator.empty() ? "{}" : "kArrEntry",
                                bHasRedirect ? "kArrRedirect" : "{}", pInvalidEn != nullptr ? CodeEmit::quoted( pInvalidEn->_name ) : string( "nullptr" ),
                                pCountEn != nullptr ? CodeEmit::quoted( pCountEn->_name ) : string( "nullptr" ), enumInfo._bIsBitFlag ? "true" : "false", aliases.view() );
        outBuffer.appendFormat( "\t\t\treturn kEnum;\n\t\t}\n\t};\n\tstatic ::sw::EnumAutoRegister s_%#_autoRegister{ &DescProvider<%#>::getDesc };\n\n", typeIdentifier, descProviderKey );
    }

    void CodeGenerator::emitEnumDataTable( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const
    {
        if ( enumInfo._dataTypeName.empty() )
            return;
        CodeEmit emit( outBuffer );
        emit.push( 3 );
        // 생성 이름공간은 `sw` 안이라 `sw` 의 이름은 그대로 닿는다. 다른 이름공간의 열거면 값이 그 이름공간의 이름을 선언에서 쓰던 대로 쓰게 한다.
        const string_view qualifiedName = enumInfo._fullyQualifiedName;
        const string_view scope         = qualifiedName.substr( 0, qualifiedName.size() - enumInfo._name.size() ); // `sw::editor::`, 전역이면 빈 글
        if ( scope.empty() == false && scope != TypeSpelling::kEngineScopePrefix )
            emit.linef( "using namespace ::%#;", scope.substr( 0, scope.rfind( "::" ) ) );
        emit.linef( "using EnumData = %#;", enumInfo._dataTypeName );
        for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
        {
            if ( en._data.empty() )
                continue;
            emit.linef( "#line %# %#", en._line, CodeEmit::quoted( _sourceFilePath ) );
            emit.linef( "static constexpr EnumData kData_%# = %#;", en._name, en._data );
        }
        const size_t lineCount = ContainerUtil::countIf( outBuffer.view(), []( const utf8 character )
        { return character == '\n'; } );
        emit.linef( "#line %# %#", lineCount + 2, CodeEmit::quoted( _outputFilePath ) ); // `#line` 은 제 다음 줄의 번호를 정한다
        emit.line( "static constexpr auto kArrData = ::sw::EnumArray<E, EnumData>::makeKeyed( {" );
        emit.push();
        for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
        {
            if ( en._data.empty() == false )
                emit.linef( "{ E::%#, kData_%# },", en._name, en._name );
        }
        emit.pop();
        emit.line( "} );" );
    }

    bool CodeGenerator::collectFlagEnums( vector<string>& outListFlagEnum ) const
    {
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            // 없는 센티널은 생성 오류다 — 경고로 두면 Invalid · Count 가 없는 열거형으로 조용히 등록된다(W-R3 d).
            if ( enumInfo._invalidEnumerator.empty() == false && CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._invalidEnumerator ) == nullptr )
            {
                SW_PARSER_LOG_ERROR_AT( "CodeGenerator.ENUMInvalidNotFound", enumInfo._site, "ENUM(Invalid=%#) not found on %#", enumInfo._invalidEnumerator, enumInfo._fullyQualifiedName );
                return false;
            }
            if ( enumInfo._countEnumerator.empty() == false && CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._countEnumerator ) == nullptr )
            {
                SW_PARSER_LOG_ERROR_AT( "CodeGenerator.ENUMCountNotFound", enumInfo._site, "ENUM(Count=%#) not found on %#", enumInfo._countEnumerator, enumInfo._fullyQualifiedName );
                return false;
            }
        }

        // 비트 연산자는 enum 마다 만들지 않고 `Core/Base/EnumUtil.h` 의 `sw::EnumUtil::IsBitFlagEnum<E>` 특수화 한 줄로 켠다(우산 `FlagOps.gen.h` 가 낸다).
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            if ( enumInfo._bIsBitFlag == false )
                continue;

            if ( enumInfo._bNamespaceScope == SW_FALSE )
            {
                // 우산은 열거형을 밖에서 다시 선언해야 하는데 클래스 안 · 이름 없는 이름공간의 열거형은 그럴 수 없어 비트 연산자 트레이트만 만들지 못한다. 레지스트리의
                // 비트플래그 표시(`EnumInfo::_bIsBitFlag`)는 그와 무관하게 유효하고, `|` · `&` 를 쓰면 그 자리에서 컴파일이 막힌다.
                // 정상 빌드에도 나오는 줄이라 빌드 로그 분류가 진단으로 세지 않게 `error:` · `note:` 를 달지 않는다.
                SW_LOG_INFO_ID( "CodeGenerator.ENUMFlagsNotDeclarable",
                                "%#: ENUM(Flags) 가 클래스 안이나 이름 없는 이름공간에 있어 비트 연산자를 만들지 않습니다(레지스트리의 비트 플래그 표시는 남습니다). 이름 있는 이름공간에 두면 만듭니다: %#",
                                enumInfo._site, enumInfo._fullyQualifiedName );
                continue;
            }
            if ( enumInfo._underlyingType.empty() )
            {
                SW_PARSER_LOG_ERROR_AT( "CodeGenerator.CouldNotDetermineUnderlying", enumInfo._site, "Could not determine the underlying integer type of ENUM(Flags): %#", enumInfo._fullyQualifiedName );
                return false;
            }

            StringBuilder<constant::buffer::kMax512> line;
            line.appendFormat( "%#\t%#", enumInfo._underlyingType, enumInfo._fullyQualifiedName );
            outListFlagEnum.push_back( line.toString() );
        }
        return true;
    }

    void CodeGenerator::emitFlagTrait( CodeEmit& emit, const string_view flagEnum )
    {
        const size_t      tab                = flagEnum.find( '\t' );
        const string_view underlyingType     = flagEnum.substr( 0, tab );
        const string_view fullyQualifiedName = flagEnum.substr( tab + 1 );
        string_view       namespacePath;
        const string_view enumName = TypeSpelling::splitLastScope( fullyQualifiedName, namespacePath );

        // 원본 헤더를 include 하지 않고 전방 선언한다(불투명 열거형 선언은 완전한 타입이라 특수화에 충분하다). 우산은 타깃의 모든 TU 에 `/FI` 로 들어가므로
        // 원본을 들이면 그 헤더가 끌어오는 것이 다른 헤더들의 include 누락을 통째로 가린다.
        if ( namespacePath.empty() )
            emit.linef( "enum class %# : %#;", enumName, underlyingType );
        else
            emit.linef( "namespace %# { enum class %# : %#; }", namespacePath, enumName, underlyingType );
        emit.linef( "template <> struct sw::EnumUtil::IsBitFlagEnum<%#> : std::true_type {};", fullyQualifiedName );
    }

    string CodeGenerator::makeCtorLookupName( const ParsedFunctionInfo& method, const ParserSession& session )
    {
        StringBuilder<constant::buffer::kMax1024> b;
        b.append( annotation::kCtorLookupName );
        if ( method._listParameter.empty() == false )
        {
            b.append( '(' );
            for ( size_t paramIndex = 0; paramIndex < method._listParameter.size(); ++paramIndex )
            {
                if ( paramIndex > 0 )
                    b.append( ',' );
                b.append( session._typeNameMap.normalize( method._listParameter[paramIndex]._typeName ) );
            }
            b.append( ')' );
        }
        return b.toString();
    }

    string CodeGenerator::makeValidateLambda( const string& name )
    {
        StringBuilder<constant::buffer::kMax256> b;
        b.appendFormat( "[]( const void* pInstance, ::sw::ValidationContext& context ) { static_cast<Self*>( const_cast<void*>( pInstance ) )->%#( context ); }", name );
        return b.toString();
    }

    string CodeGenerator::sanitizeIdentifier( string_view fullyQualifiedName )
    {
        const vector<string_view> listPart = TypeSpelling::splitScopes( fullyQualifiedName );
        string                    result;
        for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
        {
            if ( partIndex > 0 )
                result.push_back( '_' ); // `::` 하나가 `_` 하나다
            result.append( listPart[partIndex].data(), listPart[partIndex].size() );
        }
        for ( utf8& c : result )
        {
            if ( CharUtil::isIdentifierChar( c ) == false )
                c = '_';
        }
        return result;
    }

    string CodeGenerator::makeReflectBuiltinsText( const string_view moduleName )
    {
        const vector<ParserSession::BuiltinTypeRegistration> listRegistration = ParserSession::collectBuiltinTypeRegistrations();
        CodeEmitBuffer                                       out;
        out.appendFormat( "%#\n// Source: %#\n\n", sw::config::kTextReflectionBanner, sw::config::kFileReflectBuiltins );
        out.append( "#include \"pch.h\"\n"
                    "#include \"Core/Identity/SlotHandle.h\"\n"
                    "#include \"Core/Time/Duration.h\"\n"
                    "#include \"Core/Math/Color.h\"\n"
                    "#include \"Core/Math/PackedValues.h\"\n"
                    "#include \"Core/String/Name/TagID.h\"\n"
                    "#include \"Core/Time/TimePoint.h\"\n"
                    "#include \"Foundation/Base/ComponentHandle.h\"\n"
                    "#include \"Foundation/Base/GameObjectHandle.h\"\n" );
        out.append( CodeGeneratorInternal::kFoundationIncludeLine );
        out.append( CodeGeneratorInternal::kEngineIncludeLine );
        out.append( "\nnamespace sw::generated\n"
                    "{\n" );
        for ( const ParserSession::BuiltinTypeRegistration& registration : listRegistration )
        {
            const string_view                         canonical = registration._canonical;
            StringBuilder<constant::buffer::kMax1024> aliasTable;
            for ( const string& alias : registration._listAlias )
            {
                aliasTable.appendFormat( "%#\"%#\"", aliasTable.size() > 0 ? ", " : "\t\tstatic constexpr const ::utf8* kArrAlias[] = { ", alias );
            }
            const bool bAlias = aliasTable.size() > 0;
            if ( bAlias )
                aliasTable.append( " };\n" );

            out.appendFormat( "\t// --- %# ---\n\tstatic const ::sw::TypeDesc& getBuiltin_%#Desc()\n\t{\n%#", canonical, canonical, aliasTable.view() );
            out.appendFormat( "\t\tstatic constexpr ::sw::TypeDesc kType = ::sw::TypeDesc::makePrimitive( \"%#\", \"%#\", sizeof( %# ) )%#;\n\t\treturn kType;\n\t}\n", canonical, moduleName,
                              registration._cppType, bAlias ? ".withAliases( kArrAlias )" : "" );
            out.appendFormat( "\tstatic ::sw::TypeAutoRegister s_Builtin_%#_autoRegister{ &getBuiltin_%#Desc };\n\n", canonical, canonical );
        }
        out.appendFormat( "\tvoid forceLinkBuiltinTypes();\n"
                          "\tvoid forceLinkBuiltinTypes()\n"
                          "\t{\n"
                          "\t\tvolatile const void* pAnchor = &s_Builtin_%#_autoRegister;\n"
                          "\t\t(void)pAnchor;\n"
                          "\t}\n"
                          "} // namespace sw::generated\n",
                          listRegistration.front()._canonical );
        return out.toString();
    }

    string CodeGenerator::makeEditorMetadataText() const
    {
        CodeEmitBuffer buffer;
        emitEditorMetadata( buffer );
        return buffer.toString();
    }

    void CodeGenerator::emitEditorMetadata( CodeEmitBuffer& buffer ) const
    {
        buffer.appendFormat( "%#\n// Source: %#\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        buffer.append( "// 개발 전용 단위 — 에디터 메타데이터(표시 · 편집 필드, 슬라이더 범위) 줄 표를 정적 등록으로 올린다. 배포 구성은 짓지 않는다(언리얼 WITH_METADATA 와 같은 자리).\n\n"
                       "#include \"pch.h\"\n"
                       "#include \"Core/Registry/RegistrationList.h\"\n"
                       "#include \"Foundation/Reflection/PropertyEditorMetadata.h\"\n\n"
                       "namespace sw::generated::editormetadata\n"
                       "{\n"
                       "using Row = ::sw::EditorMetadataRowTable::Row;\n\n" );
        CodeEmit emit( buffer );
        bool     bAny = false;
        for ( const ParsedTypeInfo& typeInfo : _header._listType )
        {
            vector<string> listRow;
            collectTypeEditorRows( typeInfo, listRow );
            bAny = CodeGeneratorInternal::emitEditorRowTable( emit, typeInfo._fullyQualifiedName, "Type", listRow ) || bAny;
        }
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            vector<string>   listRow;
            AnnotationOutput enumOutput = AnnotationOutput::collectEditor( enumInfo );
            CodeGeneratorInternal::appendEditorRows( listRow, "Enum", "nullptr", enumOutput );
            // 열거자마다의 표시 메타(`ENUMERATOR( … )`)는 열거자 이름으로 단다 — 적은 열거자만.
            for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
            {
                AnnotationOutput output = AnnotationOutput::collectEditor( enumerator );
                CodeGeneratorInternal::appendEditorRows( listRow, "Enumerator", CodeEmit::quoted( enumerator._name ), output );
            }
            bAny = CodeGeneratorInternal::emitEditorRowTable( emit, enumInfo._fullyQualifiedName, "Enum", listRow ) || bAny;
        }
        if ( bAny == false )
            emit.linef( "// No editor metadata in %#", _sourceFilePath );
        buffer.append( "} // namespace sw::generated::editormetadata\n" );
    }

    void CodeGenerator::collectTypeEditorRows( const ParsedTypeInfo& typeInfo, vector<string>& outListRow ) const
    {
        AnnotationOutput typeOutput = AnnotationOutput::collectEditor( typeInfo );
        CodeGeneratorInternal::appendEditorRows( outListRow, "Type", "nullptr", typeOutput );

        // 이름은 등록 단위와 같다 — 프로퍼티 · 이벤트는 이름, 메서드는 찾는 이름(`FunctionInfo::_hashName`, 생성자는 `makeCtorLookupName`).
        const auto appendProperty = [&outListRow]( const ParsedPropertyInfo& prop, const utf8* pTarget )
        {
            CodeGeneratorInternal::appendEditorRows( outListRow, pTarget, CodeEmit::quoted( prop._name ), AnnotationOutput::collectEditor( prop ) );
        };
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            appendProperty( prop, "Property" );
        }
        for ( const ParsedTypeInfo::EventInfo& event : typeInfo._listEvent )
        {
            appendProperty( event._annotation, "Event" );
        }
        for ( const ParsedFunctionInfo& method : typeInfo._listMethod )
        {
            AnnotationOutput output     = AnnotationOutput::collectEditor( method );
            const string     lookupName = ( method._bConstructor != SW_FALSE ) ? makeCtorLookupName( method, _session ) : method._name;
            CodeGeneratorInternal::appendEditorRows( outListRow, "Function", CodeEmit::quoted( lookupName ), output );
        }
    }

    string CodeGenerator::emitPropertyMetadata( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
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
                            CodeGeneratorInternal::makeEditConditionExpr( typeInfo, prop.getConditionText() ) );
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
            { CodeGeneratorInternal::makeRangeReader( typeInfo, prop, prop._minRangeExpr._text ), "nullptr" },
            { CodeGeneratorInternal::makeRangeReader( typeInfo, prop, prop._maxRangeExpr._text ), "nullptr" },
            { editCondition, "nullptr" },
        } );
        if ( cells.empty() && output._listText.empty() )
            return string( "nullptr" ); // 적은 것이 없는 프로퍼티는 공유 기본값을 쓴다(힙 없음, `ReflectMetadataBox`)
        emit.linef( "static constexpr PropertyDesc::MetadataDesc kMeta%#{ %#%#%#%# };", propIndex, cells.empty() ? "{" : "{ ", cells, cells.empty() ? "}" : " }", textCells );
        StringBuilder<constant::buffer::kMax64> address;
        address.appendFormat( "&kMeta%#", propIndex );
        return address.toString();
    }

    string CodeGenerator::emitPropertyContainer( CodeEmit& emit, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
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
        emit.linef( "using NestC%#_0 = %#;", propIndex, CodeGeneratorInternal::makePropertyDeclType( prop ) );
        const ParsedPropertyInfo::ContainerNode& root        = prop._container;
        const string                             wrapperType = makeWrapperType( root._containerType, 0 );
        vector<Level>                            listLevel;
        listLevel.push_back( Level{ CodeGeneratorInternal::makeContainerCategoryExpr( root._containerCategory ), root._typeName, _session._typeNameMap.normalize( root._elementTypeName ), _session._typeNameMap.normalize( root._keyTypeName ), {} } );
        const ParsedPropertyInfo::ContainerNode* pNode            = root._elementNested.get();
        ContainerCategory                        previousCategory = root._containerCategory;
        int32                                    depth            = 1;
        // 깊이 한도는 두지 않는다 — 단계마다 앞 단계의 원소 형식 별칭(`NestC<프로퍼티>_<깊이>`)을 잇는 반복이라 몇 겹이든 같다. 예전 한도(3)는 넘는 단계를 조용히 잘랐다.
        while ( pNode != nullptr && pNode->_bIsContainer )
        {
            emit.linef( "using NestC%#_%# = typename NestC%#_%#::%#;", propIndex, depth, propIndex, depth - 1,
                        CodeGeneratorInternal::getElementTypeMember( previousCategory ) );
            StringBuilder<constant::buffer::kMax512> innerWrapper;
            innerWrapper.appendFormat( "&ContainerWrapperOf<%#>::kInstance", makeWrapperType( pNode->_containerType, depth ) );
            // 안쪽 단계의 키 이름은 정규화하지 않는다(예전 출력과 같다).
            listLevel.push_back( Level{ CodeGeneratorInternal::makeContainerCategoryExpr( pNode->_containerCategory ), pNode->_typeName, _session._typeNameMap.normalize( pNode->_elementTypeName ), pNode->_keyTypeName,
                                        innerWrapper.toString() } );
            previousCategory = pNode->_containerCategory;
            pNode            = pNode->_elementNested.get();
            ++depth;
        }
        // 표(`ReflectBuiltins.xxx` CONTAINER 줄)의 종류 · 역할이 래퍼 형식과 같은지 컴파일이 본다 — 어긋나면 이 칸의 생성 코드가 멈춘다.
        StringBuilder<constant::buffer::kMax512> wrapper;
        const ContainerTypeMap::Rule&            rule = *_session._containerTypeMap.findByWrapperStem( root._containerType ); // 줄기는 그 표의 줄에서 왔다(`PropertyResolver::fillContainerDetails`)
        wrapper.appendFormat( "ContainerWrapperOf<%#>::getChecked<%#, %#, %#>()", wrapperType, CodeGeneratorInternal::makeContainerCategoryExpr( rule._category ), rule._bState == SW_TRUE ? "true" : "false",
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

    string CodeGenerator::emitPropertyBinding( CodeEmit& emit, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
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
                                CodeGeneratorInternal::makePropertyDeclType( prop ) );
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
            b.appendFormat( "[]( void* pInstance ) { static_cast<Self*>( pInstance )->%# = static_cast<%#>( 1 ); }", prop._memberName, CodeGeneratorInternal::makePropertyDeclType( prop ) );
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

    void CodeGenerator::emitPropertyTable( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        // PROPERTY() 에 값으로 담으면 안 되는 기반 타입은 `GeneratedCodeIncludes.h` 의 검사가 막는다(타입마다 한 줄, Engine 아래 층은 그 형식을 알 수 없어 없다).
        StringBuilder<constant::buffer::kMax1024> declTypes;
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            declTypes.append( declTypes.size() > 0 ? ", " : "" );
            declTypes.append( CodeGeneratorInternal::makePropertyDeclType( prop ) );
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

    string CodeGenerator::emitPropertyRow( CodeEmit& emit, const ParsedTypeInfo& typeInfo, const ParsedPropertyInfo& prop, const uint32 propIndex ) const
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
