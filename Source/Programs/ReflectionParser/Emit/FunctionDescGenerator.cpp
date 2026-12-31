#include "pch.h"

#include "Programs/ReflectionParser/Emit/FunctionDescGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    namespace
    {
        struct FunctionDescGeneratorInternal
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
        };
    } // namespace

    FunctionDescGenerator::FunctionDescGenerator( const ParserSession& session )
        : _session{ session }
    {
    }

    bool FunctionDescGenerator::isDevOnlyMethodTable( const ParsedTypeInfo& typeInfo )
    {
        return ContainerUtil::containsIf( typeInfo._listMethod, []( const ParsedFunctionInfo& method )
        { return method.isDevOnlyRow() == false; } ) == false;
    }

    bool FunctionDescGenerator::hasHandleArgument( const ParsedTypeInfo& typeInfo )
    {
        for ( const ParsedFunctionInfo& method : typeInfo._listMethod )
        {
            for ( const ParsedParameterInfo& parameter : method._listParameter )
            {
                if ( parameter._handleTargetTypeName.empty() == false )
                    return true;
            }
        }
        return false;
    }

    string FunctionDescGenerator::makeCtorLookupName( const ParsedFunctionInfo& method, const ParserSession& session )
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

    void FunctionDescGenerator::emitMethodInvoker( CodeEmit& emit, const ParsedTypeInfo& typeInfo,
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

    void FunctionDescGenerator::emitMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        // 메서드는 상수 초기화되는 서술자 표 하나다(프로퍼티의 `kArrProperty` 와 같은 모양). 인자 표를 먼저 쓴다. 개발 도구만 부르는 줄(`ParsedFunctionInfo::isDevOnlyRow`)은 개발 구성에만 들고, 모든 줄이 그러면 표 전체를 감싼다(빈 배열을 만들지 않는다).
        const bool bDevOnlyTable = isDevOnlyMethodTable( typeInfo );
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
            listParamTable.push_back( FunctionDescGeneratorInternal::emitParameterTable( emit, tableName.toString(), method._listParameter, _session, true ) );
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
            const string returnOps  = ( method._bReturnsVoid == SW_FALSE && bConstructor == false ) ? FunctionDescGeneratorInternal::makeTypeOpsExpr( returnType ) : string( "nullptr" );
            const string callArgs   = FunctionDescGeneratorInternal::makeInvokerCallArgs( method._listParameter, _session );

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

    void FunctionDescGenerator::emitDevMethodList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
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

    void FunctionDescGenerator::emitEventList( CodeEmit& emit, const ParsedTypeInfo& typeInfo ) const
    {
        vector<string> listParamTable;
        for ( size_t eventIndex = 0; eventIndex < typeInfo._listEvent.size(); ++eventIndex )
        {
            StringBuilder<constant::buffer::kMax64> tableName;
            tableName.appendFormat( "kArrEventParam%#", static_cast<uint32>( eventIndex ) );
            listParamTable.push_back( FunctionDescGeneratorInternal::emitParameterTable( emit, tableName.toString(), typeInfo._listEvent[eventIndex]._listParameter, _session, false ) );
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
} // namespace sw
