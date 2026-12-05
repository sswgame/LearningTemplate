#include "pch.h"

#include "Engine/Serialization/Format/SchemaOrphanValue.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Serialization/Serializer/SecretText.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SchemaMigrateInternal
        {
            static bool constructWithDefaultCtor( void* pPointer, const TypeInfo& typeInfo )
            {
                const FunctionInfo* pCtor = typeInfo.findMethod( hashed_string( "$ctor" ) );
                if ( pCtor == nullptr || pCtor->_invoker.isBound() == false )
                    return false;
                pCtor->_invoker( pPointer, TaskArgs{} );
                return true;
            }

            static bool destroyIfDefaultConstructed( void* pPointer, const TypeInfo& typeInfo )
            {
                const FunctionInfo* pCtor          = typeInfo.findMethod( hashed_string( "$ctor" ) );
                const bool          bCannotDestroy = pCtor == nullptr || pCtor->_invoker.isBound() == false || typeInfo._destroyInstance == nullptr;
                if ( bCannotDestroy )
                    return false;
                typeInfo._destroyInstance( pPointer );
                return true;
            }

            static bool isStringType( hashed_string typeName )
            {
                return typeName.isPredefinedType( PredefinedNameType::NameType_string ) ||
                       typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string );
            }

            /**
             * @brief 스칼라(정수, 실수, bool) 타입 이름인지 확인합니다. `formatWirePODToString` 이 텍스트로 만들 수 있는 타입과 같습니다.
             * @details 미리 정의된 이름만 본다. 타입 레지스트리에 기대지 않으므로 원시 타입을 등록하기 전에도 같은 결과를 낸다.
             */
            static bool isScalarTypeName( hashed_string typeName )
            {
                static constexpr PredefinedNameType kArrScalarType[] = {
                    PredefinedNameType::NameType_float32, PredefinedNameType::NameType_float64, PredefinedNameType::NameType_bool,
                    PredefinedNameType::NameType_int8, PredefinedNameType::NameType_int16, PredefinedNameType::NameType_int32,
                    PredefinedNameType::NameType_int64, PredefinedNameType::NameType_uint8, PredefinedNameType::NameType_uint16,
                    PredefinedNameType::NameType_uint32, PredefinedNameType::NameType_uint64 };
                for ( const PredefinedNameType scalarType : kArrScalarType )
                {
                    if ( typeName.isPredefinedType( scalarType ) )
                        return true;
                }
                return false;
            }

            /** @brief 기록 타입이 대상과 다른 enum 이면 그 EnumInfo 를 반환합니다. 같은 enum 을 다른 이름(FQN, 짧은 이름, 별칭)으로 부른 것이면 nullptr 입니다. */
            static const EnumInfo* findOtherWireEnum( hashed_string targetTypeName, hashed_string wireTypeName )
            {
                if ( wireTypeName.empty() )
                    return nullptr;
                const TypeRegistry& registry  = engine::getSubsystem<TypeRegistry>();
                const EnumInfo*     pWireEnum = registry.findEnum( wireTypeName );
                if ( pWireEnum == nullptr || registry.findEnum( targetTypeName ) == pWireEnum )
                    return nullptr;
                return pWireEnum;
            }

            /**
             * @brief 기록 enum 의 payload 를 열거자 이름(텍스트)으로 만듭니다. XML 이 그 필드에 적었을 텍스트입니다(비트플래그는 `A | B`).
             * @details payload 를 끝까지 읽지 못하거나 모르는 열거자면 false 다. enum 은 자기 크기만큼만 쓰이므로 0 으로 둔 int64 위치에 읽는다.
             */
            static bool formatWireEnumToString( const uint8* pPayload, size_t payloadSize, hashed_string wireTypeName, const SerializeContext& context,
                                                BinaryWireVersion wireVersion, string& outText )
            {
                int64  wireValue{ 0 };
                size_t offset{ 0 };
                if ( ValueSerializer::deserializeValueBinary( MutableValueAddress{ &wireValue }, wireTypeName, pPayload, payloadSize, offset, context, wireVersion ) != FieldReadResult::Read ||
                     offset != payloadSize )
                    return false;
                StringBuilder<constant::buffer::kMax8192> ss;
                ValueSerializer::valueToText( ss, ValueAddress{ &wireValue }, wireTypeName, context );
                outText = ss.c_str();
                return true;
            }

            /**
             * @brief 글 하나로 읽는 숫자(불리언 · 정수 · 실수 · 성분이 하나인 압축 타입)인지 확인합니다.
             * @details 이름 목록이 아니라 내장 타입 표의 갈래(`ReflectBuiltinClass`)로 가른다 — 표에 타입이 늘어도 숫자로 잘못 분류되지 않는다.
             */
            static bool isNumericTypeName( hashed_string typeName )
            {
                const ReflectBuiltinClass builtinClass = ReflectBuiltinInfo::getBuiltinClass( ReflectBuiltinInfo::findBuiltinIndex( typeName ) ); // 기록 타입의 이름이라 칸 묶음이 없다
                return builtinClass == ReflectBuiltinClass::Bool || builtinClass == ReflectBuiltinClass::Number;
            }

            template <typename T>
            [[nodiscard]] static bool readPOD( const uint8* pPayload, size_t payloadSize, T& out )
            {
                if ( payloadSize != sizeof( T ) )
                    return false;
                Memory::copy( &out, pPayload, sizeof( T ) );
                return true;
            }

            /** @brief `ReadType` 으로 읽어 `PrintType` 으로 넓혀 적습니다(`to_string` 오버로드가 네 개뿐이기 때문입니다). */
            template <typename ReadType, typename PrintType>
            static bool formatPODAs( const uint8* pPayload, size_t payloadSize, string& out )
            {
                ReadType value{};
                if ( readPOD( pPayload, payloadSize, value ) == false )
                    return false;
                out = sw::to_string( static_cast<PrintType>( value ) );
                return true;
            }

            /**
             * @brief 기록 타입(wire type)을 아는 POD payload 를 그 타입의 텍스트로 만듭니다.
             * @details 크기만으로는 타입을 가를 수 없다. `sizeof(float32) == sizeof(int32)` 이고
             *          `sizeof(float64) == sizeof(int64)` 이다. 크기로만 고르면 `float32` 분기가 돌지 않아(앞의 int32 분기가
             *          먼저 걸린다) `float32` 프로퍼티를 문자열로 바꾸는 강제 변환이 `1.5f` 를 비트값 `"1069547520"` 으로 적는다.
             *          기록 타입은 바이너리 태그(`wireTypeHash`)와 `SchemaOrphanValue._wireTypeHash` 가 가지고 있다.
             * @return 기록 타입을 모르거나, 스칼라가 아니거나, payload 크기가 그 타입과 다르면 false 입니다.
             */
            static bool formatWirePODToString( const uint8* pPayload, size_t payloadSize, hashed_string wireTypeName, string& out )
            {
                if ( wireTypeName.empty() )
                    return false;

                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_float32 ) )
                    return formatPODAs<float32, float32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_float64 ) )
                    return formatPODAs<float64, float64>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_bool ) )
                {
                    // 바이트로 읽어 0 과 1 로 접는다. bool 로 memcpy 하면 0 과 1 이 아닌 바이트가 정의되지 않은 값이 된다.
                    uint8 byteValue{ 0 };
                    if ( readPOD( pPayload, payloadSize, byteValue ) == false )
                        return false;
                    out = sw::to_string( static_cast<int32>( byteValue != 0 ? 1 : 0 ) );
                    return true;
                }
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_int8 ) )
                    return formatPODAs<int8, int32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_int16 ) )
                    return formatPODAs<int16, int32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_int32 ) )
                    return formatPODAs<int32, int32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_int64 ) )
                    return formatPODAs<int64, int64>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_uint8 ) )
                    return formatPODAs<uint8, uint32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_uint16 ) )
                    return formatPODAs<uint16, uint32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_uint32 ) )
                    return formatPODAs<uint32, uint32>( pPayload, payloadSize, out );
                if ( wireTypeName.isPredefinedType( PredefinedNameType::NameType_uint64 ) )
                    return formatPODAs<uint64, uint64>( pPayload, payloadSize, out );
                return false;
            }

            /**
             * @brief 기록 타입을 모를 때 크기로 짐작합니다.
             * @warning 정수와 실수를 가를 수 없습니다(크기가 같습니다). 정수로 읽습니다. 기록 타입을 아는
             *          스칼라는 `formatWirePODToString` 이 먼저 처리하므로, 여기까지 오는 것은 기록 타입을 모르거나
             *          스칼라가 아닌(열거형 등) payload 뿐입니다.
             */
            static bool formatPODToString( const uint8* pPayload, size_t payloadSize, string& out )
            {
                if ( payloadSize == sizeof( int32 ) )
                    return formatPODAs<int32, int32>( pPayload, payloadSize, out );
                if ( payloadSize == sizeof( int64 ) )
                    return formatPODAs<int64, int64>( pPayload, payloadSize, out );
                return false;
            }

            /** @brief orphan 의 이름 해시입니다. 이름을 intern 하지 않은 orphan 은 해시만 가집니다. */
            static uint32 getOrphanNameHash( const SchemaOrphanValue& orphan )
            {
                return orphan._nameHash != 0 ? orphan._nameHash : orphan._name.getHash();
            }

            /**
             * @brief 로그에 적을 orphan 이름입니다. 적힌 텍스트가 먼저다 — 파일의 모르는 이름은 intern 하지 않아 `_name` 이 비고, 안쪽 원소의 이름은 타입 이름이 붙어 있다(`SpriteComponent._x`).
             * @details 경고와 거절 오류가 함께 쓴다(거절 오류가 `_name` 만 적어 텍스트 orphan 의 이름이 빈 글로 나왔다). 바이너리는 이름 없이 해시만 싣는다.
             */
            static string getShownName( const SchemaOrphanValue& orphan )
            {
                if ( orphan._writtenName.empty() == false )
                    return orphan._writtenName;
                if ( orphan._name.empty() == false )
                    return string( orphan._name.c_str() );
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "#%#", getOrphanNameHash( orphan ) );
                return string( resultBuilder.view() );
            }

            /**
             * @brief 로드가 성공으로 끝난 뒤 아무 데도 쓰이지 않은 orphan(읽지 못한 값, 타입에 없는 필드)을 로드마다 한 번 알립니다.
             * @details 이름은 필드마다 한 번만 적는다(컨테이너 원소가 여럿 실패해도 필드 하나로 센다).
             *          JSON, XML 의 Ignore 정책도 여기서 알린다. 숫자 필드의 "abc" 가 말없이 기본값으로 남지 않게 하려는 것이다.
             */
            static void warnDroppedOrphans( const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& listOrphan )
            {
                vector<uint32> listListedHash;
                string         names;
                for ( const SchemaOrphanValue& orphan : listOrphan )
                {
                    const string shownName = getShownName( orphan );
                    const uint32 shownHash = static_cast<uint32>( hashed_string::computeHash( string_view{ shownName } ) );
                    if ( VectorUtil::contains( listListedHash, shownHash ) )
                        continue;
                    listListedHash.push_back( shownHash );

                    if ( names.empty() == false )
                        names += ", ";
                    names += shownName;
                }
                if ( listListedHash.empty() )
                    return;
                SW_LOG_WARNING_ID( "Schema.FieldsDropped", "%#: dropped %# saved field(s) that the type does not have or could not read: %#", typeInfo._name.c_str(),
                                   static_cast<uint32>( listListedHash.size() ), names );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void* createScratchInstance( const TypeInfo& typeInfo, vector<uint8>& listStorage )
    {
        if ( typeInfo._size == 0 )
            return nullptr;
        listStorage.assign( typeInfo._size, 0 );
        void* pBase = listStorage.data();

        if ( SchemaMigrateInternal::constructWithDefaultCtor( pBase, typeInfo ) )
            return pBase;

        // 칸 차례(기반부터)는 걷기 한 곳이 정한다(`ReflectPropertyVisitor`). 값 주소는 걷기가 준다(비트필드는 nullptr — 만들 것이 없다).
        const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
        (void)propertyVisitor.visitProperties( typeInfo, pBase, [&]( const ReflectVisitField& field )
        {
            const PropertyInfo& prop         = field._property;
            void* const         pPropPointer = field._pValue;
            if ( pPropPointer == nullptr )
                return ReflectVisitFlow::Continue;
            NestedContainerInfo shape = prop.getContainerShape();
            if ( shape._wrapper != nullptr )
            {
                shape._wrapper->constructEmpty( pPropPointer );
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_string ) )
            {
                sw_placement_new( pPropPointer ) string();
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string ) )
            {
                sw_placement_new( pPropPointer ) hashed_string();
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_atomic_bool ) )
            {
                sw_placement_new( pPropPointer ) reflected_atomic<bool>();
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_TagID ) )
            {
                sw_placement_new( pPropPointer ) TagID();
            }
            else
            {
                const TypeInfo* pNested = prop.resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._pType;
                if ( pNested != nullptr )
                    SchemaMigrateInternal::constructWithDefaultCtor( pPropPointer, *pNested );
            }
            return ReflectVisitFlow::Continue;
        } );
        return pBase;
    }

    void destroyScratchInstance( void* pInstance, const TypeInfo& typeInfo )
    {
        if ( pInstance == nullptr )
            return;
        if ( SchemaMigrateInternal::destroyIfDefaultConstructed( pInstance, typeInfo ) )
            return;
        const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
        (void)propertyVisitor.visitProperties( typeInfo, pInstance, [&]( const ReflectVisitField& field )
        {
            const PropertyInfo& prop         = field._property;
            void* const         pPropPointer = field._pValue;
            if ( pPropPointer == nullptr )
                return ReflectVisitFlow::Continue;
            NestedContainerInfo shape = prop.getContainerShape();
            if ( shape._wrapper != nullptr )
            {
                shape._wrapper->destroyContainer( pPropPointer );
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_string ) )
            {
                std::destroy_at( static_cast<string*>( pPropPointer ) );
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string ) )
            {
                std::destroy_at( static_cast<hashed_string*>( pPropPointer ) );
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_atomic_bool ) )
            {
                std::destroy_at( static_cast<reflected_atomic<bool>*>( pPropPointer ) );
            }
            else if ( prop._typeName.isPredefinedType( PredefinedNameType::NameType_TagID ) )
            {
                std::destroy_at( static_cast<TagID*>( pPropPointer ) );
            }
            else
            {
                const TypeInfo* pNested = prop.resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._pType;
                if ( pNested != nullptr )
                    SchemaMigrateInternal::destroyIfDefaultConstructed( pPropPointer, *pNested );
            }
            return ReflectVisitFlow::Continue;
        } );
    }

    bool isValueOnlyCoercion( hashed_string targetTypeName, hashed_string wireTypeName )
    {
        if ( wireTypeName.empty() || wireTypeName == targetTypeName )
            return false;
        // 기록 타입이 다른 enum 이면 열거자 이름으로만 옮긴다. 제 타입으로 다시 읽으면 이름 해시가 수로 읽힌다.
        if ( SchemaMigrateInternal::findOtherWireEnum( targetTypeName, wireTypeName ) != nullptr )
            return true;
        if ( SchemaMigrateInternal::isScalarTypeName( wireTypeName ) == false )
            return false;
        return SchemaMigrateInternal::isScalarTypeName( targetTypeName ) || SchemaMigrateInternal::isStringType( targetTypeName );
    }

    hashed_string findWireTypeName( uint32 wireTypeHash )
    {
        return engine::getSubsystem<TypeRegistry>().findWireTypeNameByHash( wireTypeHash );
    }

    FieldReadResult tryCoerceBinaryPayload( MutableValueAddress value, hashed_string targetTypeName, const uint8* pPayload, size_t payloadSize,
                                            const SerializeContext& context, hashed_string wireTypeName, BinaryWireVersion wireVersion )
    {
        void* const pValuePointer = value.get();
        if ( pValuePointer == nullptr || pPayload == nullptr )
            return FieldReadResult::FieldFailed;

        // 값으로만 옮기는 쌍이면(`isValueOnlyCoercion`) 기록 값을 텍스트로 만들어 대상 타입으로 다시 읽는다(JSON, XML 과 같은 규칙이다).
        //  - 기록 타입을 아는 스칼라 → 다른 스칼라나 문자열. 아래의 제 타입 읽기를 먼저 하면 크기가 같은 스칼라는 비트가 그대로 재해석되고
        //    (int32 100 → float32 1.4e-43), 문자열은 int32 0 을 길이 0 으로 읽어 "" 가 된다. 값으로 못 옮기면(float32 1.5 → int32) 실패다.
        //  - 기록 타입이 다른 enum → 열거자 이름. 문자열은 이름을, 같은 이름이 있는 enum 은 그 열거자를 받고, 수는 받지 않는다(XML 에 적힌 이름과 같다).
        //    제 타입 읽기로 가면 열거자 이름 해시(4 바이트)가 int32, float32 로 그대로 읽힌다.
        // payload 크기가 기록 타입과 안 맞아도(손상) 재해석하지 않고 실패로 끝낸다.
        if ( isValueOnlyCoercion( targetTypeName, wireTypeName ) )
        {
            string     wireText;
            const bool bWireEnum  = SchemaMigrateInternal::findOtherWireEnum( targetTypeName, wireTypeName ) != nullptr;
            const bool bFormatted = bWireEnum ? SchemaMigrateInternal::formatWireEnumToString( pPayload, payloadSize, wireTypeName, context, wireVersion, wireText )
                                              : SchemaMigrateInternal::formatWirePODToString( pPayload, payloadSize, wireTypeName, wireText );
            if ( bFormatted == false )
                return FieldReadResult::FieldFailed;
            return ContainerVisitor::makeFieldResult( parseTextValueCoerced( value, targetTypeName, wireText, context ) );
        }

        // 값 하나로 읽을 수 없는 대상(컨테이너 프로퍼티의 `map` · `vector` 같은 이름, 처리기 없는 타입)은 강제 변환 대상이 아니다. 값 읽기를 시도하지 않는다.
        if ( ValueSerializer::hasBinaryValueCodec( targetTypeName, context ) == false )
            return FieldReadResult::FieldFailed;

        size_t offset{ 0 };
        switch ( ValueSerializer::deserializeValueBinary( value, targetTypeName, pPayload, payloadSize, offset, context, wireVersion ) )
        {
            case FieldReadResult::Read:
            {
                if ( offset == payloadSize )
                    return FieldReadResult::Read;
                break;
            }
            case FieldReadResult::FieldFailed:
            {
                break;
            }
            case FieldReadResult::ObjectRejected:
            {
                // 구조체 안의 금지된 필드다. 다른 해석을 더 해 보면 그것이 칸 실패로 낮아진다.
                return FieldReadResult::ObjectRejected;
            }
        }

        // POD → 문자열. 기록 타입을 아는 스칼라는 위에서 끝났으므로 여기서는 크기로 짐작한다(정수와 실수를 가르지 못한다).
        if ( SchemaMigrateInternal::isStringType( targetTypeName ) )
        {
            string asText;
            if ( SchemaMigrateInternal::formatPODToString( pPayload, payloadSize, asText ) )
                return ContainerVisitor::makeFieldResult( parseTextValueCoerced( value, targetTypeName, asText, context ) );

            // 길이 접두 문자열 blob 은 맨 앞의 제 타입 읽기가 이미 다뤘다. 여기서는 길이가 맞으면 접두 뒤 바이트를 텍스트로 읽어 본다
            if ( payloadSize >= sizeof( uint32 ) )
            {
                uint32 length{ 0 };
                Memory::copy( &length, pPayload, sizeof( uint32 ) );
                if ( sizeof( uint32 ) + length == payloadSize )
                {
                    const string_view textValue{ reinterpret_cast<const utf8*>( pPayload + sizeof( uint32 ) ), length };
                    return ContainerVisitor::makeFieldResult( parseTextValueCoerced( value, targetTypeName, textValue, context ) );
                }
            }
        }

        // 문자열 blob → 숫자
        if ( SchemaMigrateInternal::isNumericTypeName( targetTypeName ) && payloadSize >= sizeof( uint32 ) )
        {
            uint32 length{ 0 };
            Memory::copy( &length, pPayload, sizeof( uint32 ) );
            if ( sizeof( uint32 ) + length == payloadSize )
            {
                const string_view textValue{ reinterpret_cast<const utf8*>( pPayload + sizeof( uint32 ) ), length };
                return ContainerVisitor::makeFieldResult( parseTextValueCoerced( value, targetTypeName, textValue, context ) );
            }
        }

        // 크기가 같은 POD 를 그대로 재해석한다(int32↔float32 등). 마지막 수단이다.
        offset                                        = 0;
        const SerializeContext::BinaryReadFn* pReader = context.findBinaryReader( targetTypeName );
        if ( pReader != nullptr )
        {
            if ( ( *pReader )( pValuePointer, pPayload, payloadSize, offset ) && offset == payloadSize )
                return FieldReadResult::Read;
        }

        return FieldReadResult::FieldFailed;
    }

    FieldReadResult tryCoercePropertyBinary( const PropertyInfo& prop, const MutableObjectAddress instance, const uint8* pPayload, const size_t payloadSize,
                                             const SerializeContext& context, const hashed_string wireTypeName, const BinaryWireVersion wireVersion )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return FieldReadResult::FieldFailed;
        if ( prop._bIsBitField == SW_TRUE )
        {
            // 비트필드는 주소를 가질 수 없어 임시 bool 에 옮기고 그 비트만 쓴다. 실패하면 비트는 그대로다.
            bool                  bValue = prop.getValue<bool>( pInstance );
            const FieldReadResult result = tryCoerceBinaryPayload( MutableValueAddress{ &bValue }, hashed_string( "bool" ), pPayload, payloadSize, context, wireTypeName, wireVersion );
            switch ( result )
            {
                case FieldReadResult::Read:
                {
                    prop.setValue<bool>( pInstance, bValue );
                    return FieldReadResult::Read;
                }
                case FieldReadResult::FieldFailed:
                case FieldReadResult::ObjectRejected:
                {
                    return result;
                }
            }
            return FieldReadResult::ObjectRejected;
        }
        void* const pValue = prop.getRawPointer( pInstance );
        if ( pValue == nullptr )
            return FieldReadResult::FieldFailed;
        return tryCoerceBinaryPayload( MutableValueAddress{ pValue }, prop._typeName, pPayload, payloadSize, context, wireTypeName, wireVersion );
    }

    bool applyPropertyTextCoerced( const PropertyInfo& prop, const MutableObjectAddress instance, const string_view valueString, const SerializeContext& context )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return false;
        if ( prop._bIsBitField == SW_TRUE )
        {
            bool bValue = prop.getValue<bool>( pInstance );
            if ( parseTextValueCoerced( MutableValueAddress{ &bValue }, hashed_string( "bool" ), valueString, context ) == false )
                return false;
            prop.setValue<bool>( pInstance, bValue );
            return true;
        }
        void* const pValue = prop.getRawPointer( pInstance );
        return pValue != nullptr && parseTextValueCoerced( MutableValueAddress{ pValue }, prop._typeName, prop.findValueBinding(), valueString, context );
    }

    bool parseTextValueCoerced( MutableValueAddress value, hashed_string typeName, string_view valueString,
                                const SerializeContext& context )
    {
        return parseTextValueCoerced( value, typeName, nullptr, valueString, context );
    }

    bool parseTextValueCoerced( MutableValueAddress value, hashed_string typeName, const ReflectValueBinding* pBinding, string_view valueString,
                                const SerializeContext& context )
    {
        void* const pValuePointer = value.get();
        if ( pValuePointer == nullptr )
            return false;

        const string_view stripped = StringUtil::trimQuotes( valueString );
        if ( ValueSerializer::parseTextValue( value, typeName, pBinding, valueString, context ) )
            return true;
        if ( stripped.data() != valueString.data() || stripped.size() != valueString.size() )
        {
            if ( ValueSerializer::parseTextValue( value, typeName, pBinding, stripped, context ) )
                return true;
        }

        // 숫자로 기록된 값 → 문자열. 대상이 문자열 타입이면 텍스트를 그대로 담는다.
        if ( SchemaMigrateInternal::isStringType( typeName ) )
        {
            // `isStringType` 이 미리 정의된 두 이름만 받으므로 같은 이름으로 가른다.
            if ( typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string ) )
            {
                *static_cast<hashed_string*>( pValuePointer ) =
                    hashed_string( stripped.data(), static_cast<uint32>( stripped.size() ) );
            }
            else
            {
                *static_cast<string*>( pValuePointer ) = string( stripped );
            }
            return true;
        }

        return false;
    }

    bool finishVersionedRead( uint32 fromVersion, uint32 currentVersion, const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& listOrphan,
                              SchemaOrphanPolicy orphanPolicy )
    {
        if ( fromVersion != currentVersion )
        {
            SW_LOG_ERROR_ID( "Schema.VersionMismatch", "(%#) schema version %# does not match the supported %# - rewrite the data (no migration before the first release) (%# orphans: %#)",
                             typeInfo._name.c_str(), fromVersion, currentVersion, static_cast<uint32>( listOrphan.size() ),
                             listOrphan.empty() ? string{} : SchemaMigrateInternal::getShownName( listOrphan[0] ) );
            return false;
        }
        if ( orphanPolicy == SchemaOrphanPolicy::Reject && listOrphan.empty() == false )
        {
            SW_LOG_ERROR_ID( "Schema.OrphansRejected", "(%#) schema version %# has %# unknown or unreadable field(s) and the format rejects them (first: %#) - rewrite the data (no migration before the first release)",
                             typeInfo._name.c_str(), fromVersion, static_cast<uint32>( listOrphan.size() ), SchemaMigrateInternal::getShownName( listOrphan[0] ) );
            return false;
        }
        // 받아 주는 로드다(JSON, XML 의 Ignore 정책, 또는 orphan 이 없다). orphan 은 모두 버려진다.
        SchemaMigrateInternal::warnDroppedOrphans( typeInfo, listOrphan );
        return true;
    }

} // namespace sw

namespace sw
{
    bool runVersionedDeserialize( const uint32 streamVersion, const MutableObjectAddress instance, const TypeInfo& typeInfo,
                                  uint32 currentVersion, SchemaVersionSource versionSource, SchemaOrphanPolicy orphanPolicy,
                                  const SoftDeserializeFn& softDeserialize )
    {
        if ( softDeserialize.isBound() == false )
            return false;

        vector<SchemaOrphanValue> listOrphan;
        const bool                bStreamVersion = versionSource == SchemaVersionSource::Stream;
        // 스트림 판은 본문 앞에서 이미 안다 — 다른 판이면 본문을 읽기 전에 거절해 대상 객체를 건드리지 않는다(읽고 나서 거절하면 거절한 값이 객체에 남았다).
        // 언리얼이 패키지 요약의 버전을 보고 로드를 거절하는 것과 같은 자리다. 본문 안 판(JSON · XML)은 본문과 함께 읽혀 이 앞검사가 없다.
        if ( bStreamVersion && streamVersion != currentVersion )
            return finishVersionedRead( streamVersion, currentVersion, typeInfo, listOrphan, orphanPolicy );

        uint32 softVersion{ 0 };
        if ( softDeserialize( instance, typeInfo, listOrphan, softVersion ) == false )
            return false;

        // 포맷마다 갈리는 한 줄은 orphan 정책이다. 텍스트는 orphan 을 버리고 통과시키고, 바이너리는 거절한다(`SchemaOrphanPolicy` 의 계약).
        return finishVersionedRead( bStreamVersion ? streamVersion : softVersion, currentVersion, typeInfo, listOrphan, orphanPolicy );
    }

    SerializeRead runPayloadVersionedRead( const MutableObjectAddress instance, const TypeInfo& typeInfo, const SerializeReadParams& params, const PayloadSoftReadFn& softRead )
    {
        SerializeReadResult      softResult{ SerializeReadResult::NotParsed };
        uint32                   readVersion{ 0 };
        const SchemaOrphanPolicy orphanPolicy = params.getStrictness() == ReadStrictness::Soft ? SchemaOrphanPolicy::Ignore : SchemaOrphanPolicy::Reject;
        const bool               bRead        = runVersionedDeserialize(
            0, instance, typeInfo, params.getExpectedVersion(), SchemaVersionSource::Payload, orphanPolicy,
            SW_DELEGATE_LAMBDA( SoftDeserializeFn,
                                                     [&]( const MutableObjectAddress target, const TypeInfo& targetType, vector<SchemaOrphanValue>& listOrphan, uint32& outSoftVersion ) -> bool
                             {
            softResult  = softRead( target, targetType, listOrphan, outSoftVersion );
            readVersion = outSoftVersion;
            return softResult == SerializeReadResult::Read;
        } ) );
        if ( bRead )
            return { SerializeReadResult::Read, readVersion };
        if ( softResult == SerializeReadResult::NotParsed )
            return { softResult, readVersion };
        return { readVersion != params.getExpectedVersion() ? SerializeReadResult::VersionMismatch : SerializeReadResult::Rejected, readVersion };
    }
} // namespace sw

namespace sw
{
    SchemaOrphanValue SchemaOrphanValue::makeUnknownName( const string_view writtenName, const utf8* pOwnerTypeName, string text )
    {
        SchemaOrphanValue orphan;
        orphan._name     = hashed_string::findInterned( writtenName );
        orphan._nameHash = hashed_string::computeHash( writtenName );
        orphan._text     = std::move( text );
        // 버렸다고 알릴 때 찍을 이름 — 위의 `_name` 은 intern 된 이름일 때만 찬다
        if ( StringUtil::isNullOrEmpty( pOwnerTypeName ) == false )
        {
            orphan._writtenName = pOwnerTypeName;
            orphan._writtenName += '.';
        }
        orphan._writtenName += writtenName;
        return orphan;
    }

    SchemaOrphanValue SchemaOrphanValue::makeUnreadableText( const PropertyInfo& prop, string text )
    {
        // 비밀 형식의 글 처리기는 읽기가 늘 실패해 원문이 여기로 온다. orphan 글은 오류 로그(`Serialization.OrphanValue`)와 다시 쓰기로 나가므로 비밀 칸은 값을 싣지 않는다.
        const auto isSecretType = []( const hashed_string& typeName )
        { return typeName == SecretText::StaticType()->_name || typeName == SecretBytes::StaticType()->_name || typeName == Secret32::StaticType()->_name; };
        SchemaOrphanValue orphan;
        orphan._name     = prop._name;
        orphan._nameHash = prop.getNameHash();
        if ( isSecretType( prop._typeName ) || isSecretType( prop._elementTypeName ) || isSecretType( prop._keyTypeName ) )
        {
            StringUtil::wipeSecret( text );
            orphan._text = kSecretRedactedText;
        }
        else
        {
            orphan._text = std::move( text );
        }
        return orphan;
    }

    SchemaOrphanValue SchemaOrphanValue::makeBinary( const hashed_string name, const uint32 nameHash, const uint32 wireTypeHash, const uint8* pBytes, const uint32 byteCount,
                                                     const BinaryWireVersion wireVersion )
    {
        SchemaOrphanValue orphan;
        orphan._name         = name;
        orphan._nameHash     = nameHash != 0 ? nameHash : name.getHash();
        orphan._wireTypeHash = wireTypeHash;
        orphan._wireVersion  = wireVersion;
        orphan._listBinary.assign( pBytes, pBytes + byteCount );
        return orphan;
    }
} // namespace sw
