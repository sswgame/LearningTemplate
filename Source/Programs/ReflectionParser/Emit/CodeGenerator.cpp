#include "pch.h"

#include "Programs/ReflectionParser/Emit/CodeGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/ReflectionSchema/FunctionNetRole.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Emit/LayoutSchema/LayoutSchemaGenerator.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/ContainerTypeMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct CodeGeneratorInternal
        {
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

            /** @brief 서술자에 잇는 조각 `.<함수>( <인자> )` 입니다(`TypeDesc::withX`). */
            static string makeCall( const utf8* pFunction, const string_view argument )
            {
                StringBuilder<constant::buffer::kMax256> b;
                b.appendFormat( ".%#( %# )", pFunction, argument );
                return b.toString();
            }

            /**
             * @brief 등록기 특수화(`Registrar<열쇠>`)의 열쇠입니다. 보통 FQN 이고, 숨은 중첩 형식이면 `RegistrarKey_<ID>` 를 @p outKeyDeclaration 의 전방 선언과 함께 돌려줍니다.
             * @details 이름공간 범위의 특수화 머리 · 등록 변수는 바깥 형식의 friend 가 아니라 private 이름을 쓰면 C++17 에서 접근 오류다. 열쇠 구조체로 특수화하면 숨은 이름은
             *          `Registrar` 본문 안(바깥 형식의 `REFLECT_BODY()` 가 주는 template friend)에서만 쓰인다.
             */
            static string makeRegistrarKey( const bool bHidden, const string& registrarName, const string& fqn, string& outKeyDeclaration )
            {
                outKeyDeclaration.clear();
                if ( bHidden == false )
                    return fqn;
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "\t// %# 는 숨은 중첩 형식이다 — 특수화 열쇠로 이름을 대신한다(본문은 바깥 형식의 REFLECT_BODY friend 안이다)\n\tstruct ", fqn );
                const uint32 keyStart = builder.size();
                builder.appendFormat( "RegistrarKey_%#", registrarName );
                const uint32 keyLength = builder.size() - keyStart;
                builder.append( ";\n" );
                // 열쇠 이름은 선언 글 안의 한 토막이다 — 버퍼가 다 자란 뒤에 잘라 낸다.
                outKeyDeclaration = builder.toString();
                return string( builder.view().substr( keyStart, keyLength ) );
            }

            /** @brief 이름 또는 FQN으로 enumerator 를 찾습니다. */
            static const ParsedEnumeratorInfo* findEnumerator( const ParsedEnumInfo& enumInfo, string_view enumeratorText )
            {
                if ( enumeratorText.empty() )
                    return nullptr;
                const string_view leaf = TypeSpelling::scopeLeaf( enumeratorText );
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    if ( en._name == enumeratorText || en._name == leaf )
                        return &en;
                }
                return nullptr;
            }

            /** @brief 에디터 메타데이터 한 묶음을 개발 전용 단위의 줄(`EditorMetadataRow`)들로 더합니다. @p nameExpr 은 대상의 이름 글(타입 · 열거형 자신이면 `nullptr`)입니다. */
            static void appendEditorRows( vector<string>& outListRow, const utf8* pTarget, const string& nameExpr, const AnnotationOutput& output )
            {
                const auto append = [&outListRow]( const string_view row )
                { outListRow.push_back( string( row ) ); };
                for ( const auto& [field, text] : output._listText )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Target::%#, Field::%#, %#, %# },", pTarget, field, nameExpr, CodeEmit::quoted( text ) );
                    append( row.view() );
                }
                for ( const string& flag : output._listFlag )
                {
                    StringBuilder<constant::buffer::kMax256> row;
                    row.appendFormat( "{ Target::%#, Field::%#, %# },", pTarget, flag, nameExpr );
                    append( row.view() );
                }
                for ( const auto& [key, value] : output._listCustomMeta )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Target::%#, Field::CustomMeta, %#, %#, %# },", pTarget, nameExpr, CodeEmit::quoted( value ), CodeEmit::quoted( key ) );
                    append( row.view() );
                }
            }

            /** @brief 에디터 메타데이터 줄 표와 정적 등록(@p pKind 는 `Type` · `Enum`)을 출력합니다. 줄이 없으면 아무것도 쓰지 않고 false 입니다. */
            static bool emitEditorRowTable( CodeEmit& emit, const string& fqn, const utf8* pKind, const vector<string>& listRow )
            {
                if ( listRow.empty() )
                    return false;
                const string id = CodeGenerator::sanitizeIdentifier( fqn );
                emit.linef( "// ── %#", fqn );
                emit.linef( "static constexpr ::sw::EditorMetadataRow kRows_%#[] =", id );
                emit.line( "{" );
                emit.push();
                for ( const string& row : listRow )
                {
                    emit.line( row );
                }
                emit.pop();
                emit.line( "};" );
                emit.linef( "static const ::sw::%#EditorMetadataSource    s_%#_editorMetadata{ { %#, kRows_%#, %#u } };", pKind, id, CodeEmit::quoted( fqn ), id,
                            static_cast<uint32>( listRow.size() ) );
                emit.linef( "static const ::sw::%#EditorMetadataRegistrar s_%#_editorMetadataRegistrar{ &s_%#_editorMetadata };", pKind, id, id );
                emit.blank();
                return true;
            }
        };

        /**
         * @brief 열거형 하나를 불투명(opaque) 선언으로 앞세웁니다.
         * @details `namespace sw::editor { enum class EditorPanelFlags : unsigned char; }` 형태입니다.
         *          네임스페이스가 없으면(전역 열거형) 선언만 씁니다. 기반 타입은 원본 철자를 쓰므로
         *          원본이 `uint8` 이어도 `unsigned char` 로 나오고, 같은 타입이라 재선언이 어긋나지
         *          않습니다.
         */
        void emitEnumForwardDeclaration( CodeEmit& emit, const ParsedEnumInfo& enumInfo )
        {
            string_view       namespacePath;
            const string_view enumName = TypeSpelling::splitLastScope( enumInfo._fullyQualifiedName, namespacePath );

            if ( namespacePath.empty() )
            {
                emit.linef( "enum class %# : %#;", enumName, enumInfo._underlyingType );
                return;
            }
            emit.linef( "namespace %# { enum class %# : %#; }", namespacePath, enumName, enumInfo._underlyingType );
        }
    } // namespace
} // namespace sw

namespace sw
{
    CodeGenerator::CodeGenerator( const ParsedHeader& header, const LayoutSchemaGenerator& layoutSchema, const string& sourceFilePath,
                                  const ParserSession& session, const string& moduleName )
        : _header{ header }
        , _layoutSchema{ layoutSchema }
        , _session{ session }
        , _sourceFilePath{ sourceFilePath }
        , _moduleName{ moduleName }
    {
    }

    string CodeGenerator::makeSourceText() const
    {
        CodeEmitBuffer buffer;
        if ( _header._listType.empty() && _header._listEnum.empty() )
        {
            buffer.appendFormat( "// No reflected types found in %#\n", _sourceFilePath );
            return buffer.toString();
        }

        emitFileHeader( buffer );
        emitRegistrationBody( buffer );
        return buffer.toString();
    }

    string CodeGenerator::makeInlineText() const
    {
        CodeEmitBuffer buffer;
        if ( _header._listType.empty() && _header._listEnum.empty() )
        {
            buffer.appendFormat( "// No reflected types found in %#\n", _sourceFilePath );
            return buffer.toString();
        }

        // 원본을 include 하지 않는다. 이 파일은 원본(.cpp)의 끝에서 그 .cpp 안으로 들어간다.
        buffer.appendFormat( "%#\n// Source: %#\n// Include this file at the end of the source, at global scope.\n\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        // 파서가 그 .cpp 를 다시 읽을 때 지난 생성 글을 보지 않게 한다. 지운 형식을 가리키는 옛 등록 코드가 파싱을 깨뜨린다.
        buffer.appendFormat( "%#\n", emitdirective::kIfndefParser );
        buffer.append( "#include \"Engine/Object/HasSerializeState.h\"\n\n" );
        emitRegistrationBody( buffer );
        // 에디터 메타데이터는 헤더 입력이면 따로 짓는 개발 전용 단위다. 여기서는 따로 지을 수 없어 배포 구성에서 전처리로 뺀다.
        buffer.append( "#if !defined( SW_SHIPPING )\n" );
        emitEditorMetadata( buffer );
        buffer.appendFormat( "#endif // !defined( SW_SHIPPING )\n%#\n", emitdirective::kEndif );
        return buffer.toString();
    }

    void CodeGenerator::emitRegistrationBody( CodeEmitBuffer& buffer ) const
    {
        // 타입 핸들 인자의 확인(`ComponentHandleArgument`)은 씬 매니저를 보므로, 그런 인자가 있는 산출물만 그 헤더를 넣는다(모든 .gen.cpp 가 매니저를 끌어오지 않는다).
        if ( hasHandleArgument() )
            buffer.append( "#include \"Engine/Object/GameObject/ComponentHandleArgument.h\"\n\n" );
        // 일괄 틱 등록도 같은 규칙이다 — 그런 타입이 있는 산출물만 레지스트리 헤더를 넣는다.
        const bool bTickBatch = VectorUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo.needsTickRegistration(); } );
        if ( bTickBatch )
            buffer.append( "#include \"Engine/Object/GameObject/Tick/TickBatchRegistrySubsystem.h\"\n\n" );
        // 값 형식의 상태 코덱을 묶는 칸이 있는 산출물만 `StateIO.h` 를 넣는다(`ReflectGenerated.h` 는 끌지 않는다).
        if ( hasStateValueProperty() )
            buffer.append( "#include \"Engine/Serialization/Serializer/StateIO.h\"\n\n" );
        buffer.append( emitdirective::kGeneratedNsOpen );
        for ( size_t typeIndex = 0; typeIndex < _header._listType.size(); ++typeIndex )
        {
            emitTypeRegistrar( buffer, _header._listType[typeIndex], typeIndex );
            emitTickBatchRegistration( buffer, _header._listType[typeIndex] );
        }
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            emitEnumRegistrar( buffer, enumInfo );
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
        // 상태 형식 안쪽 구조체의 칸은 `RuntimeState` 표시 없이 Transient 만 빼고 실린다(`StateIOReflected` 의 `isCarried`) — 묶는 규칙도 같아야 안쪽 `Countdown` 칸이 코덱을 받는다.
        const bool bNotCarried = prop._bTransient == SW_TRUE || prop._bIsBitField == SW_TRUE || prop._bIsAccessor == SW_TRUE;
        if ( bNotCarried )
            return false;
        return _session._typeNameMap.findTraits( prop.getLeafTypeName() ) == nullptr;
    }

    bool CodeGenerator::hasStateValueProperty() const
    {
        return VectorUtil::containsIf( _header._listType, [this]( const ParsedTypeInfo& typeInfo )
        { return VectorUtil::containsIf( typeInfo._listProperty, [this]( const ParsedPropertyInfo& prop )
          { return needsStateValue( prop ); } ); } );
    }

    void CodeGenerator::emitFileHeader( CodeEmitBuffer& outBuffer ) const
    {
        outBuffer.appendFormat( "%#\n// Source: %#\n\n#include \"pch.h\"\n#include \"Engine/Object/HasSerializeState.h\"\n#include \"%#\"\n", sw::config::kTextReflectionBanner,
                                _sourceFilePath, _sourceFilePath );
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
            emit.line( "auto* self = static_cast<Self*>( objPtr );" );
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
        // 메서드는 상수 초기화되는 서술자 표 하나다(프로퍼티의 `kProperties` 와 같은 모양). 인자 표를 먼저 쓴다.
        vector<string> listParamTable;
        for ( size_t methodIndex = 0; methodIndex < typeInfo._listMethod.size(); ++methodIndex )
        {
            const ParsedFunctionInfo&               method = typeInfo._listMethod[methodIndex];
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kMethodParams%#", static_cast<uint32>( methodIndex ) );
            listParamTable.push_back( CodeGeneratorInternal::emitParameterTable( emit, tableName.toString(), method._listParameter, _session, true ) );
            // 상수가 0 이면 "함수 상한 없음" 과 구별되지 않는다 — 컴파일에서 멈춘다.
            if ( method._maxCallsPerSecondName.empty() == false )
                emit.linef( "static_assert( ( %# ) >= 1, \"MaxCallsPerSecond must be at least 1\" );", method._maxCallsPerSecondName );
        }
        emit.line( "static constexpr FunctionDesc kMethods[] =" );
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
            if ( method._maxCallsPerSecondName.empty() )
                maxCalls.appendFormat( "%#u", method._maxCallsPerSecond );
            else
                maxCalls.appendFormat( "static_cast<::uint32>( %# )", method._maxCallsPerSecondName );
            emit.linef( "%#, %#, %#", CodeEmit::flagExpr( output._listFlag, "FunctionMetadataFlag" ), CodeEmit::enumeratorExpr( "sw::FunctionNetRole", toString( output._netRole ) ),
                        maxCalls.view() );
            emit.pop();
            emit.line( "}," );
        }
        emit.pop();
        emit.line( "};" );
    }

    void CodeGenerator::emitEventList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        vector<string> listParamTable;
        for ( size_t eventIndex = 0; eventIndex < typeInfo._listEvent.size(); ++eventIndex )
        {
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kEventParams%#", static_cast<uint32>( eventIndex ) );
            listParamTable.push_back( CodeGeneratorInternal::emitParameterTable( emit, tableName.toString(), typeInfo._listEvent[eventIndex]._listParameter, _session, false ) );
        }
        emit.line( "static constexpr EventDesc kEvents[] =" );
        emit.line( "{" );
        emit.push();
        for ( size_t eventIndex = 0; eventIndex < typeInfo._listEvent.size(); ++eventIndex )
        {
            const ParsedEventInfo& event = typeInfo._listEvent[eventIndex];
            // 묶기 · 부르기 · 인자 변환 표는 필드 타입(`MulticastDelegate<void( Args... )>`)에서 템플릿이 만든다. 이벤트가 받는 애노테이션은 표시 메타뿐이라(개발 전용 단위) 런타임 칸이 없다.
            emit.linef( "{ %#, offsetof( Self, %# ), %#, %#u, &::sw::ReflectEventOpsOf<decltype( Self::%# )>::kOps },", CodeEmit::quoted( event._annotation._name ), event._memberName,
                        listParamTable[eventIndex], static_cast<uint32>( event._listParameter.size() ), event._memberName );
        }
        emit.pop();
        emit.line( "};" );
    }

    void CodeGenerator::emitTypeRegistrar( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo, const size_t typeIndex ) const
    {
        const string registrarName = sanitizeIdentifier( typeInfo._fullyQualifiedName );
        string       keyDeclaration;
        const string registrarKey = CodeGeneratorInternal::makeRegistrarKey( typeInfo._bHidden == SW_TRUE, registrarName, typeInfo._fullyQualifiedName, keyDeclaration );
        outBuffer.append( keyDeclaration );
        outBuffer.appendFormat( "\t// ── %#\n\ttemplate <>\n\tstruct Registrar<%#>\n\t{\n\t\tstatic const ::sw::TypeDesc& getDesc()\n\t\t{\n\t\t\tusing Self = %#;\n",
                                typeInfo._fullyQualifiedName, registrarKey, typeInfo._fullyQualifiedName );

        CodeEmit emit( outBuffer );
        emit.push( 3 );

        // `StaticType()` 의 놓친 경로는 헤더 인라인이라 컴파일러가 잘라 낸 이름(`swStaticTypeName`)으로 레지스트리를 찾는다. 등록 이름과 어긋나면 여기서 컴파일이 멈춘다.
        if ( typeInfo.needsTypeAPI() )
        {
            emit.linef( "static_assert( Self::swStaticTypeName().isSame( %# ), \"REFLECT_BODY type name of %# differs from its registered FQN - StaticType() would not find it\" );",
                        CodeEmit::quoted( typeInfo._fullyQualifiedName ), typeInfo._fullyQualifiedName );
        }

        // 개발 명령 · 감시 값(`FUNCTION( DevCommand | Watch )` · `PROPERTY( Watch )`)은 개발 도구가 형식 이름으로 인스턴스를 찾는다. 컴포넌트가 아니면 이름이 형식 이름과 같은 서브시스템이어야 한다.
        const bool bHasDevEntry = VectorUtil::containsIf( typeInfo._listMethod, []( const ParsedFunctionInfo& method )
        { return method._devCommand.empty() == false || method._watch.empty() == false; } ) ||
                                  VectorUtil::containsIf( typeInfo._listProperty, []( const ParsedPropertyInfo& prop )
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
            const bool bDevEntry = method._devCommand.empty() == false || method._watch.empty() == false;
            if ( bDevEntry && method._tooltip.empty() )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( DevCommand | Watch ) needs a Tooltip - it is the help line\" );", typeInfo._name, method._name );
            // 감시 값의 인자는 단계의 `key` 하나다(글에서 바꾼다). 값을 못 내면 `optional` 로 비운다 — 오류 형식이 있는 `expected` 는 감시 값이 읽을 꼴이 아니다.
            const bool bBadWatchSignature = method._bReturnsVoid == SW_TRUE || method._listParameter.size() > 1 || method._bReturnsExpected == SW_TRUE;
            if ( method._watch.empty() == false && bBadWatchSignature )
            {
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( Watch ) returns a number, bool, enum, text or optional of one and takes at most the key\" );",
                            typeInfo._name, method._name );
            }
            // 개발 명령의 실패 까닭은 `expected<void>` 의 오류 글이다. 값을 함께 내는 `expected<T>` 는 장치가 읽지 않아 실패가 성공으로 보인다.
            const bool bReturnsExpectedValue = method._bReturnsExpected == SW_TRUE && method._bReturnsExpectedVoid == SW_FALSE;
            if ( method._devCommand.empty() == false && bReturnsExpectedValue )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( DevCommand ) returns expected<void> to carry the failure reason\" );", typeInfo._name, method._name );
            // 시계는 벽시계 하나만 고른다 — 다른 값을 조용히 시뮬레이션 감시 값으로 두면 `WaitUntil` 의 시한 규칙이 틀린다.
            const bool bWallClockWatch = method._clock == "Wall" && method._watch.empty() == false;
            if ( method._clock.empty() == false && bWallClockWatch == false )
                emit.linef( "static_assert( sizeof( Self ) == 0, \"%#::%#: FUNCTION( Clock ) is Clock = Wall on a FUNCTION( Watch )\" );", typeInfo._name, method._name );
        }
        if ( bHasDevEntry && typeInfo._bComponent == SW_FALSE )
        {
            emit.linef( "static_assert( std::is_base_of_v<::sw::Subsystem, Self>, \"%#: FUNCTION( DevCommand | Watch ) and PROPERTY( Watch ) need a Component or a Subsystem\" );", typeInfo._name );
            emit.linef( "static_assert( ::sw::string_view( Self::kSubsystemName ) == %#,\"%#::kSubsystemName must equal its type name - dev tools find the subsystem by that name\" );",
                        CodeEmit::quoted( typeInfo._name ), typeInfo._name );
        }

        // 서술자에 이을 조각이며 적은 것만 잇는다(`TypeDesc::withX`). 부모는 리플렉션된 형식일 때만 적는다. 리플렉션 밖 기반(`Subsystem` 같은 Core 인터페이스)은
        // 등록부 사슬에 없어 끊긴 고리가 된다(언리얼 UCLASS 사슬도 UObject 계열 기반만 잇는다).
        vector<string> listPart;
        {
            StringBuilder<constant::buffer::kMax512> head;
            head.appendFormat( "makeTypeDesc<Self>( %#, %#, %#, %# )", CodeEmit::quoted( typeInfo._name ), CodeEmit::quoted( typeInfo._fullyQualifiedName ),
                               CodeEmit::quoted( typeInfo._bParentReflected == SW_TRUE ? typeInfo._parentFQN : string{} ), CodeEmit::quoted( _moduleName ) );
            listPart.push_back( head.toString() );
        }
        vector<string> listFlag;
        if ( typeInfo._bAbstract )
            listFlag.emplace_back( "Abstract" );
        if ( typeInfo._bStatic )
            listFlag.emplace_back( "Static" );
        if ( typeInfo._bInterface == SW_TRUE )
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
        if ( typeInfo._versionName.empty() == false || typeInfo._version != 0 )
        {
            StringBuilder<constant::buffer::kMax256> version;
            if ( typeInfo._versionName.empty() == false )
                version.appendFormat( "static_cast<::uint32>( %# )", typeInfo._versionName );
            else
                version.appendFormat( "%#u", typeInfo._version );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withVersion", version.view() ) );
        }
        // 내보낸 인터페이스 한 줄 = 표 한 칸(이름, 포트 오프셋). 포트가 그 인터페이스를 잇는지는 컴파일러가 본다 — 오프셋으로 되돌리는 캐스트의 전제다.
        if ( typeInfo._listInterfaceExport.empty() == false )
        {
            for ( const ParsedInterfaceExport& entry : typeInfo._listInterfaceExport )
            {
                emit.linef( "static_assert( std::is_base_of_v<::%#, decltype( Self::%# )>, \"port %# must derive from %#\" );", entry._interfaceFQN, entry._portMember,
                            entry._portMember, entry._interfaceSpelling );
            }
            emit.line( "static constexpr TypeInterfaceDesc kInterfaces[] =" );
            emit.line( "{" );
            emit.push();
            for ( const ParsedInterfaceExport& entry : typeInfo._listInterfaceExport )
            {
                emit.linef( "{ %#, static_cast<::uint32>( offsetof( Self, %# ) ) },", CodeEmit::quoted( entry._interfaceFQN ), entry._portMember );
            }
            emit.pop();
            emit.line( "};" );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withInterfaces", "kInterfaces" ) );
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
        const auto addTextTable = [&emit, &listPart]( const utf8* pTableName, const utf8* pWith, const vector<string>& listText )
        {
            if ( listText.empty() )
                return;
            emit.textTable( pTableName, listText );
            listPart.push_back( CodeGeneratorInternal::makeCall( pWith, pTableName ) );
        };
        addTextTable( "kRemovedFieldNames", "withRemovedFieldNames", typeInfo._listRemovedField );
        addTextTable( "kTypeAliases", "withAliases", CodeGeneratorInternal::makeAliasList( typeInfo._listAlias, typeInfo._fullyQualifiedName ) );
        addTextTable( "kRetiredTypeNames", "withRetiredTypeNames", typeInfo._listRemovedType );

        if ( typeInfo._listProperty.empty() == false )
        {
            emitPropertyTable( emit, typeInfo );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withProperties", "kProperties" ) );
        }
        if ( typeInfo._listEvent.empty() == false )
        {
            emitEventList( emit, typeInfo );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withEvents", "kEvents" ) );
        }
        if ( typeInfo._listMethod.empty() == false )
        {
            emitMethodList( emit, typeInfo );
            listPart.push_back( CodeGeneratorInternal::makeCall( "withMethods", "kMethods" ) );
        }
        _layoutSchema.emitRegistration( emit, typeIndex );
        listPart.push_back( CodeGeneratorInternal::makeCall( "withLayoutSchema", "&s_layoutSchema" ) );

        emit.line( "static constexpr TypeDesc kType =" );
        emit.push();
        for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
        {
            emit.linef( "%#%#", listPart[partIndex], partIndex + 1 == listPart.size() ? ";" : "" );
        }
        emit.pop();
        outBuffer.appendFormat( "\t\t\treturn kType;\n\t\t}\n\t};\n\tstatic ::sw::TypeRegistrar s_%#_registrar{ &Registrar<%#>::getDesc };\n\n", registrarName, registrarKey );
    }

    void CodeGenerator::emitTickBatchRegistration( CodeEmitBuffer& outBuffer, const ParsedTypeInfo& typeInfo ) const
    {
        // 등록 줄 모양은 틱 런타임(5-3)이 정한 `SW_REGISTER_TICK_TYPE( 타입, 모드 )` 하나다 — 손 등록과 같은 줄. 모드를 적지 않은 형식은 `makeDeclaredTickEntry` 줄이고,
        // 틱 함수를 직접 선언했는지는 그 줄이 컴파일에서 정한다(생성기는 메서드 이름 · 인자 수를 보지 않는다).
        if ( typeInfo.needsTickRegistration() == false )
            return;
        CodeEmit emit( outBuffer );
        emit.push( 1 );
        const string id = sanitizeIdentifier( typeInfo._fullyQualifiedName );
        if ( typeInfo._tickMode.empty() )
        {
            emit.linef( "static constexpr utf8 kTickBatchScopeName_%#[] = \"GT.Scene.tickBatch.%#\";", id, typeInfo._name );
            emit.linef( "static ::sw::TickBatchRegistrar s_%#_tickBatch{ ::sw::makeDeclaredTickEntry<%#, kTickBatchScopeName_%#>() };", id, typeInfo._fullyQualifiedName, id );
            emit.line( "" );
            return;
        }
        // 생성 이름공간(`sw::generated`)은 `sw` 안이라 `sw` 바로 아래 타입은 짧은 이름으로 닿는다. 다른 이름공간의 타입은 매크로가 이름을 붙여 쓰지 못해(토큰 붙이기) 같은 줄을 펼쳐 쓴다.
        const string_view qualifiedName = typeInfo._fullyQualifiedName;
        const string_view swPrefix      = "sw::";
        if ( StringUtil::startsWith( qualifiedName, swPrefix ) && qualifiedName.substr( swPrefix.size() ) == string_view( typeInfo._name ) )
        {
            emit.linef( "SW_REGISTER_TICK_TYPE( %#, %# );", typeInfo._name, typeInfo._tickMode );
        }
        else
        {
            emit.linef( "static constexpr utf8 kTickBatchScopeName_%#[] = \"GT.Scene.tickBatch.%#\";", id, typeInfo._name );
            emit.linef( "static ::sw::TickBatchRegistrar s_%#_tickBatch{ ::sw::TickBatchRegistrySubsystem::Entry{ &%#::StaticType, &::sw::TickBatchOf<%#, kTickBatchScopeName_%#>::tickRange, ::sw::TickMode::%# } };",
                        id, typeInfo._fullyQualifiedName, typeInfo._fullyQualifiedName, id, typeInfo._tickMode );
        }
        emit.line( "" );
    }

    void CodeGenerator::emitEnumRegistrar( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const
    {
        const string registrarName = sanitizeIdentifier( enumInfo._fullyQualifiedName );

        const ParsedEnumeratorInfo* invalidEn = CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._invalidEnumerator );
        const ParsedEnumeratorInfo* countEn   = CodeGeneratorInternal::findEnumerator( enumInfo, enumInfo._countEnumerator );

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
            emitTable( "kArrEntry", [&]()
            {
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( en._name ), en._name );
                }
            } );
        }

        // 옛 열거자 이름(이름 변경 · 지운 열거자의 대체)은 지금 이름과 따로 둔다. 읽기는 지금 이름에 없을 때만 이 표를 본다. 대상은 `AstVisitor` 가 이미 확인했다.
        const bool bHasRedirect = enumInfo._listValueAlias.empty() == false || enumInfo._listRemovedEnumerator.empty() == false;
        if ( bHasRedirect )
        {
            emitTable( "kArrRedirect", [&]()
            {
                for ( const vector<pair<string, string>>* pListRedirect : { &enumInfo._listValueAlias, &enumInfo._listRemovedEnumerator } )
                {
                    for ( const auto& [oldName, targetName] : *pListRedirect )
                    {
                        const ParsedEnumeratorInfo* pTarget = CodeGeneratorInternal::findEnumerator( enumInfo, targetName );
                        tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( oldName ), pTarget->_name );
                    }
                }
            } );
        }

        StringBuilder<constant::buffer::kMax64> aliases;
        const vector<string>                    listAlias = CodeGeneratorInternal::makeAliasList( enumInfo._listAlias, enumInfo._fullyQualifiedName );
        if ( listAlias.empty() == false )
        {
            tableEmit.textTable( "kEnumAliases", listAlias );
            aliases.appendFormat( ", kEnumAliases, %#u", static_cast<uint32>( listAlias.size() ) );
        }

        // 열거형의 커스텀 메타는 에디터 메타데이터다 — 개발 전용 단위가 낸다(`makeEditorMetadataText`).
        string       keyDeclaration;
        const string registrarKey = CodeGeneratorInternal::makeRegistrarKey( enumInfo._bHidden == SW_TRUE, registrarName, enumInfo._fullyQualifiedName, keyDeclaration );
        outBuffer.append( keyDeclaration );
        outBuffer.appendFormat( "\t// ── %#\n\ttemplate <>\n\tstruct Registrar<%#>\n\t{\n\t\tstatic const ::sw::EnumInfoDesc& getDesc()\n\t\t{\n\t\t\tusing E = ::%#;\n%#",
                                enumInfo._fullyQualifiedName, registrarKey, enumInfo._fullyQualifiedName, tableBuffer.view() );
        outBuffer.appendFormat( "\t\t\tstatic constexpr ::sw::EnumInfoDesc kEnum{ \"%#\", \"%#\", \"%#\", %#, %#, %#, %#, %#, sizeof( E ), std::is_signed_v<std::underlying_type_t<E>>%# };\n",
                                enumInfo._name, enumInfo._fullyQualifiedName, _moduleName, enumInfo._listEnumerator.empty() ? "{}" : "kArrEntry",
                                bHasRedirect ? "kArrRedirect" : "{}", invalidEn != nullptr ? CodeEmit::quoted( invalidEn->_name ) : string( "nullptr" ),
                                countEn != nullptr ? CodeEmit::quoted( countEn->_name ) : string( "nullptr" ), enumInfo._bIsBitFlag ? "true" : "false", aliases.view() );
        outBuffer.appendFormat( "\t\t\treturn kEnum;\n\t\t}\n\t};\n\tstatic ::sw::EnumRegistrar s_%#_registrar{ &Registrar<%#>::getDesc };\n\n", registrarName, registrarKey );
    }

    bool CodeGenerator::makeHeaderText( string& outText ) const
    {
        CodeEmitBuffer buffer;
        CodeEmit       emit( buffer );
        emit.line( sw::config::kTextReflectionBanner );
        emit.line( emitdirective::kPragmaOnce );
        emit.blank();

        bool bNeedFlags = false;
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            if ( enumInfo._bIsBitFlag == SW_TRUE )
                bNeedFlags = true;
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

        if ( bNeedFlags )
        {
            // 비트 연산자(|, &, ^, ~, |=, &=, ^=)와 hasFlag/hasAnyFlag/setFlag/clearFlag 는 enum 마다
            // 코드젠하지 않고, Core/Base/EnumUtil.h 의 제네릭 sw::IsBitFlagEnum<E> 트레이트와 전역
            // 스코프 SFINAE 연산자로 통일한다. 로직이 모든 enum 에서 같아 타입별 코드젠이 필요
            // 없다. 여기서는 그 트레이트를 켜는(opt-in) 한 줄짜리 명시적 특수화만 생성한다.
            //
            // 열거형을 전방 선언한 뒤 특수화한다. 원본 헤더를 include 하지 않는다. 이 파일을
            // 모으는 우산(`FlagOps.gen.h`)이 타깃 전 TU 에 `/FI` 로 들어가므로, 여기서 원본 헤더를
            // 들이면 그 헤더가 끌어오는 것 전부가 모든 TU 에 이미 있는 이름이 되어 다른 헤더들의
            // include 누락을 통째로 가린다. 불투명 열거형 선언은 완전한 타입이라 특수화에 이것으로 충분하다.
            // 같은 이유로 `EnumUtil.h` 는 `<type_traits>` 밖을 include 하지 않는다.
            emit.line( "#include \"Core/Base/EnumUtil.h\"" );
            emit.blank();
            for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
            {
                if ( enumInfo._bIsBitFlag == SW_FALSE )
                    continue;

                if ( enumInfo._bNestedInType != SW_FALSE )
                {
                    // 클래스 안의 열거형은 밖에서 전방 선언할 수 없어 비트 연산자 트레이트만
                    // 코드젠하지 못한다. 레지스트리의 비트플래그 표시(`EnumInfo::_bIsBitFlag`)는 그와
                    // 무관하게 유효하다. 인스펙터와 문자열 변환은 연산자를 쓰지 않는다. 그래서
                    // 여기서 멈추지 않고 연산자만 건너뛴다.
                    //
                    // 여기서 코드젠을 실패시키면 중첩 열거형이 `ENUM( Flags )` 를 쓸 수 없다. `|` · `&` 를 쓰면 그 자리에서
                    // 컴파일이 막히므로 조용히 잘못될 여지는 없다 — 조치할 것이 없으니 Warning 이 아니라 Info 다.
                    SW_PARSER_LOG_INFO_AT( "CodeGenerator.ENUMFlagsInsideClass", enumInfo._site, "ENUM(Flags) is inside a class, so bit operators are not generated (the bit-flag marking in the registry is kept): %#", enumInfo._fullyQualifiedName );
                    continue;
                }
                if ( enumInfo._underlyingType.empty() )
                {
                    SW_PARSER_LOG_ERROR_AT( "CodeGenerator.CouldNotDetermineUnderlying", enumInfo._site, "Could not determine the underlying integer type of ENUM(Flags): %#", enumInfo._fullyQualifiedName );
                    return false;
                }

                emitEnumForwardDeclaration( emit, enumInfo );
                emit.linef( "template <> struct sw::IsBitFlagEnum<%#> : std::true_type {};", enumInfo._fullyQualifiedName );
                emit.blank();
            }
        }

        outText = buffer.toString();
        return true;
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

    string CodeGenerator::sanitizeIdentifier( string_view fqn )
    {
        const vector<string_view> listPart = TypeSpelling::splitScopes( fqn );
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
                       "using Target = ::sw::EditorMetadataTarget;\n"
                       "using Field  = ::sw::EditorMetadataField;\n\n" );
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
            AnnotationOutput output = AnnotationOutput::collectEditor( prop );
            const string     name   = CodeEmit::quoted( prop._name );
            CodeGeneratorInternal::appendEditorRows( outListRow, pTarget, name, output );
            const auto appendNumber = [&outListRow, &name, pTarget]( const utf8* pField, const float32 value )
            {
                StringBuilder<constant::buffer::kMax256> row;
                row.appendFormat( "{ Target::%#, Field::%#, %#, nullptr, nullptr, %# },", pTarget, pField, name, CodeEmit::floatLiteral( value ) );
                outListRow.push_back( row.toString() );
            };
            if ( prop._bHasUIMinRange != SW_FALSE )
                appendNumber( "UIMinRange", prop._uiMinRange );
            if ( prop._bHasUIMaxRange != SW_FALSE )
                appendNumber( "UIMaxRange", prop._uiMaxRange );
        };
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            appendProperty( prop, "Property" );
        }
        for ( const ParsedEventInfo& event : typeInfo._listEvent )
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
} // namespace sw
