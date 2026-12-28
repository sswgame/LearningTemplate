#include "pch.h"

#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SchemaOrphanValueInternal
        {
            /** @brief 멤버별 스크래치에서 기본값으로 세우고 부술 내장 값 하나입니다. 세우기와 부수기가 이 표 하나를 본다(두 목록이 어긋나면 세운 것을 안 부순다). */
            struct ScratchValueOps
            {
                PredefinedNameType _typeName;
                void ( *_pConstruct )( void* );
                void ( *_pDestroy )( void* );
            };

            template <typename T>
            static constexpr ScratchValueOps makeScratchOps( const PredefinedNameType typeName )
            {
                return ScratchValueOps{ typeName, []( void* pValue )
                { sw_placement_new( pValue ) T(); }, []( void* pValue )
                { std::destroy_at( static_cast<T*>( pValue ) ); } };
            }

            static const ScratchValueOps* findScratchOps( const hashed_string& typeName )
            {
                static constexpr ScratchValueOps kOps[] = {
                    makeScratchOps<string>( PredefinedNameType::NameType_string ), makeScratchOps<hashed_string>( PredefinedNameType::NameType_hashed_string ),
                    makeScratchOps<reflected_atomic<bool>>( PredefinedNameType::NameType_atomic_bool ), makeScratchOps<TagID>( PredefinedNameType::NameType_TagID ) };
                for ( const ScratchValueOps& ops : kOps )
                {
                    if ( typeName.isPredefinedType( ops._typeName ) )
                        return &ops;
                }
                return nullptr;
            }

            ENUM()
            enum class ScratchStep : uint8
            {
                Construct,
                Destroy,
            };

            /** @brief `$ctor` 짝이 없는 형식을 칸마다 세우거나 부숩니다. 칸 차례(기반부터)와 값 주소는 걷기가 정한다(비트필드는 nullptr — 할 것이 없다). */
            static void applyToProperties( void* pBase, const TypeInfo& typeInfo, const ScratchStep step )
            {
                const bool                   bConstruct = step == ScratchStep::Construct;
                const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
                (void)propertyVisitor.visitProperties( typeInfo, pBase, [bConstruct]( const ReflectVisitField& field )
                {
                    const PropertyInfo& prop         = field._property;
                    void* const         pPropPointer = field._pValue;
                    if ( pPropPointer == nullptr )
                        return ReflectVisitFlow::Continue;
                    const NestedContainerInfo& shape = prop._container;
                    if ( shape._pWrapper != nullptr )
                    {
                        if ( bConstruct )
                            shape._pWrapper->constructEmpty( pPropPointer );
                        else
                            shape._pWrapper->destroyContainer( pPropPointer );
                        return ReflectVisitFlow::Continue;
                    }
                    if ( const ScratchValueOps* pOps = findScratchOps( prop._typeName ) )
                    {
                        ( bConstruct ? pOps->_pConstruct : pOps->_pDestroy )( pPropPointer );
                        return ReflectVisitFlow::Continue;
                    }
                    const TypeInfo* pNested = prop.resolveValueTypes( engine::getSubsystem<TypeRegistry>() )._pType;
                    if ( pNested == nullptr )
                        return ReflectVisitFlow::Continue;
                    if ( bConstruct )
                        (void)constructWithDefaultCtor( pPropPointer, *pNested );
                    else
                        (void)destroyIfDefaultConstructed( pPropPointer, *pNested );
                    return ReflectVisitFlow::Continue;
                } );
            }

            /**
             * @brief 형식의 생성자(`$ctor`)와 파괴(`_destroyInstance`)가 짝으로 있으면 생성자입니다. 하나라도 없으면 nullptr 입니다.
             * @details 생성과 파괴가 같은 판정을 쓴다. 생성자로 세우고 칸 단위로 부수면 반사 밖 멤버가 파괴되지 않고, 반대면 세우지 않은 것을 부순다.
             */
            static const FunctionInfo* findPairedCtor( const TypeInfo& typeInfo )
            {
                const FunctionInfo* pCtor   = typeInfo.findMethod( hashed_string( "$ctor" ), TypeScope::Own );
                const bool          bNoCtor = pCtor == nullptr || pCtor->_invoker.isBound() == false;
                if ( bNoCtor || typeInfo._destroyInstance == nullptr )
                    return nullptr;
                return pCtor;
            }

            static bool constructWithDefaultCtor( void* pPointer, const TypeInfo& typeInfo )
            {
                const FunctionInfo* pCtor = findPairedCtor( typeInfo );
                if ( pCtor == nullptr )
                    return false;
                pCtor->_invoker( pPointer, TaskArgs{} );
                return true;
            }

            static bool destroyIfDefaultConstructed( void* pPointer, const TypeInfo& typeInfo )
            {
                if ( findPairedCtor( typeInfo ) == nullptr )
                    return false;
                typeInfo._destroyInstance( pPointer );
                return true;
            }

            static bool isStringType( const hashed_string& typeName )
            {
                return typeName.isPredefinedType( PredefinedNameType::NameType_string ) ||
                       typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string );
            }

            /** @brief 기록 타입이 대상과 다른 enum 이면 그 EnumInfo 를 반환합니다. 같은 enum 을 다른 이름(FQN, 짧은 이름, 별칭)으로 부른 것이면 nullptr 입니다. */
            static const EnumInfo* findOtherWireEnum( const hashed_string& targetTypeName, const hashed_string& wireTypeName )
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
            static bool formatWireEnumToString( const uint8* pPayload, size_t payloadSize, const hashed_string& wireTypeName, const SerializeContext& context,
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
             * @details 이름 목록이 아니라 내장 타입 표의 갈래(`ReflectBuiltinType`)로 가른다 — 표에 타입이 늘어도 숫자로 잘못 분류되지 않는다.
             */
            static bool isNumericTypeName( const hashed_string& typeName )
            {
                const ReflectBuiltinType builtinClass = ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinInfo::findBuiltinIndex( typeName, engine::getSubsystem<TypeRegistry>() ) ); // 기록 타입의 이름이라 칸 묶음이 없다
                return builtinClass == ReflectBuiltinType::Bool || builtinClass == ReflectBuiltinType::Number;
            }

            template <typename T>
            [[nodiscard]] static bool readPOD( const uint8* pPayload, size_t payloadSize, T& outValue )
            {
                if ( payloadSize != sizeof( T ) )
                    return false;
                Memory::copy( &outValue, pPayload, sizeof( T ) );
                return true;
            }

            /** @brief `ReadType` 으로 읽어 `PrintType` 으로 넓혀 적습니다(`to_string` 오버로드가 네 개뿐이기 때문입니다). */
            template <typename ReadType, typename PrintType>
            static bool formatPODAs( const uint8* pPayload, size_t payloadSize, string& outValue )
            {
                ReadType value{};
                if ( readPOD( pPayload, payloadSize, value ) == false )
                    return false;
                outValue = sw::to_string( static_cast<PrintType>( value ) );
                return true;
            }

            /** @brief 바이트로 읽어 0 과 1 로 접는다. bool 로 memcpy 하면 0 과 1 이 아닌 바이트가 정의되지 않은 값이 된다. */
            static bool formatBoolPOD( const uint8* pPayload, size_t payloadSize, string& outValue )
            {
                uint8 byteValue{ 0 };
                if ( readPOD( pPayload, payloadSize, byteValue ) == false )
                    return false;
                outValue = sw::to_string( static_cast<int32>( byteValue != 0 ? 1 : 0 ) );
                return true;
            }

            /** @brief 기록 스칼라(정수, 실수, bool) 하나와 그 payload 를 글로 만드는 함수입니다. */
            struct WireScalar
            {
                PredefinedNameType _typeName;
                bool ( *_pFormat )( const uint8*, size_t, string& );
            };

            /**
             * @brief 스칼라 타입 이름이면 그 줄입니다. 강제 변환 판정(`SchemaReadUtil::isValueOnlyCoercion`)과 글 만들기가 이 표 하나를 본다.
             * @details 미리 정의된 이름만 본다. 타입 레지스트리에 기대지 않으므로 원시 타입을 등록하기 전에도 같은 결과를 낸다.
             *          크기만으로는 타입을 가를 수 없다(`sizeof(float32) == sizeof(int32)`) — 크기로 고르면 `1.5f` 가 비트값 `"1069547520"` 으로 적힌다.
             */
            static const WireScalar* findWireScalar( const hashed_string& typeName )
            {
                static constexpr WireScalar kScalars[] = {
                    { PredefinedNameType::NameType_float32, &formatPODAs<float32, float32> },
                    { PredefinedNameType::NameType_float64, &formatPODAs<float64, float64> },
                    { PredefinedNameType::NameType_bool, &formatBoolPOD },
                    { PredefinedNameType::NameType_int8, &formatPODAs<int8, int32> },
                    { PredefinedNameType::NameType_int16, &formatPODAs<int16, int32> },
                    { PredefinedNameType::NameType_int32, &formatPODAs<int32, int32> },
                    { PredefinedNameType::NameType_int64, &formatPODAs<int64, int64> },
                    { PredefinedNameType::NameType_uint8, &formatPODAs<uint8, uint32> },
                    { PredefinedNameType::NameType_uint16, &formatPODAs<uint16, uint32> },
                    { PredefinedNameType::NameType_uint32, &formatPODAs<uint32, uint32> },
                    { PredefinedNameType::NameType_uint64, &formatPODAs<uint64, uint64> }
                };
                if ( typeName.empty() )
                    return nullptr;
                for ( const WireScalar& scalar : kScalars )
                {
                    if ( typeName.isPredefinedType( scalar._typeName ) )
                        return &scalar;
                }
                return nullptr;
            }

            /** @brief 길이 접두(uint32)가 payload 크기와 맞는 글 blob 이면 그 글입니다. 크기가 같은 POD 를 글로 재해석하지 않는다. */
            [[nodiscard]] static bool readTextBlob( const uint8* pPayload, size_t payloadSize, string_view& outText )
            {
                if ( payloadSize < sizeof( uint32 ) )
                    return false;
                uint32 length{ 0 };
                Memory::copy( &length, pPayload, sizeof( uint32 ) );
                if ( sizeof( uint32 ) + length != payloadSize )
                    return false;
                outText = string_view{ reinterpret_cast<const utf8*>( pPayload + sizeof( uint32 ) ), length };
                return true;
            }

            /**
             * @brief 로드가 성공으로 끝난 뒤 아무 데도 쓰이지 않은 orphan(읽지 못한 값, 타입에 없는 필드)을 로드마다 한 번 알립니다.
             * @details 이름은 필드마다 한 번만 센다(컨테이너 원소가 여럿 실패해도 필드 하나). 이름 자체로 가른다(32 비트 해시로 가르면 다른 이름이 하나로 접힌다).
             *          로그에는 앞 `kMaxListedNames` 개만 적고 나머지는 수로 적는다(모르는 이름이 수만 개인 파일이 로그 한 줄을 끝없이 늘리지 않게).
             *          JSON, XML 의 Ignore 정책도 여기서 알린다. 숫자 필드의 "abc" 가 말없이 기본값으로 남지 않게 하려는 것이다.
             */
            static void warnDroppedOrphans( const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& orphans )
            {
                constexpr uint32      kMaxListedNames = 16;
                unordered_set<string> shownNameSet;
                string                names;
                for ( const SchemaOrphanValue& orphan : orphans )
                {
                    string     shownName = orphan.getDisplayName();
                    const bool bListed   = shownNameSet.size() < kMaxListedNames;
                    if ( shownNameSet.insert( shownName ).second == false || bListed == false )
                        continue;
                    if ( names.empty() == false )
                        names += ", ";
                    names += shownName;
                }
                if ( shownNameSet.empty() )
                    return;
                const uint32 fieldCount = static_cast<uint32>( shownNameSet.size() );
                if ( fieldCount > kMaxListedNames )
                    StringBuilder<>::appendFormatTo( names, " and %# more", fieldCount - kMaxListedNames );
                SW_LOG_WARNING_ID( "Schema.FieldsDropped", "%#: dropped %# saved field(s) that the type does not have or could not read: %#", typeInfo._name.c_str(), fieldCount, names );
            }
        };
    } // namespace

    void* SchemaReadUtil::createScratchInstance( const TypeInfo& typeInfo, vector<uint8>& storages )
    {
        if ( typeInfo._size == 0 )
            return nullptr;
        storages.assign( typeInfo._size, 0 );
        void* pBase = storages.data();
        if ( SchemaOrphanValueInternal::constructWithDefaultCtor( pBase, typeInfo ) == false )
            SchemaOrphanValueInternal::applyToProperties( pBase, typeInfo, SchemaOrphanValueInternal::ScratchStep::Construct );
        return pBase;
    }

    void SchemaReadUtil::destroyScratchInstance( void* pInstance, const TypeInfo& typeInfo )
    {
        if ( pInstance == nullptr )
            return;
        if ( SchemaOrphanValueInternal::destroyIfDefaultConstructed( pInstance, typeInfo ) == false )
            SchemaOrphanValueInternal::applyToProperties( pInstance, typeInfo, SchemaOrphanValueInternal::ScratchStep::Destroy );
    }

    bool SchemaReadUtil::isValueOnlyCoercion( const hashed_string& targetTypeName, const hashed_string& wireTypeName )
    {
        if ( wireTypeName.empty() || wireTypeName == targetTypeName )
            return false;
        // 기록 타입이 다른 enum 이면 열거자 이름으로만 옮긴다. 제 타입으로 다시 읽으면 이름 해시가 수로 읽힌다.
        if ( SchemaOrphanValueInternal::findOtherWireEnum( targetTypeName, wireTypeName ) != nullptr )
            return true;
        if ( SchemaOrphanValueInternal::findWireScalar( wireTypeName ) == nullptr )
            return false;
        return SchemaOrphanValueInternal::findWireScalar( targetTypeName ) != nullptr || SchemaOrphanValueInternal::isStringType( targetTypeName );
    }

    hashed_string SchemaReadUtil::findWireTypeName( uint32 wireTypeHash )
    {
        return engine::getSubsystem<TypeRegistry>().findWireTypeNameByHash( wireTypeHash );
    }

    FieldReadResult SchemaReadUtil::tryCoerceBinaryPayload( MutableValueAddress value, const hashed_string& targetTypeName, const uint8* pPayload, size_t payloadSize,
                                                            const SerializeContext& context, const hashed_string& wireTypeName, BinaryWireVersion wireVersion )
    {
        void* const pValuePointer = value.get();
        if ( pValuePointer == nullptr || pPayload == nullptr )
            return FieldReadResult::FieldFailed;
        // 기록 타입을 모르면(지운 enum · 지운 타입) 바이트의 뜻을 모른다. 제 타입으로 읽어도 크기가 같은 값의 비트 재해석이라 orphan 으로 넘긴다.
        if ( wireTypeName.empty() )
            return FieldReadResult::FieldFailed;

        // 값으로만 옮기는 쌍이면(`SchemaReadUtil::isValueOnlyCoercion`) 기록 값을 텍스트로 만들어 대상 타입으로 다시 읽는다(JSON, XML 과 같은 규칙이다).
        //  - 기록 타입을 아는 스칼라 → 다른 스칼라나 문자열. 아래의 제 타입 읽기를 먼저 하면 크기가 같은 스칼라는 비트가 그대로 재해석되고
        //    (int32 100 → float32 1.4e-43), 문자열은 int32 0 을 길이 0 으로 읽어 "" 가 된다. 값으로 못 옮기면(float32 1.5 → int32) 실패다.
        //  - 기록 타입이 다른 enum → 열거자 이름. 문자열은 이름을, 같은 이름이 있는 enum 은 그 열거자를 받고, 수는 받지 않는다(XML 에 적힌 이름과 같다).
        //    제 타입 읽기로 가면 열거자 이름 해시(4 바이트)가 int32, float32 로 그대로 읽힌다.
        // payload 크기가 기록 타입과 안 맞아도(손상) 재해석하지 않고 실패로 끝낸다.
        if ( SchemaReadUtil::isValueOnlyCoercion( targetTypeName, wireTypeName ) )
        {
            string                                       wireText;
            const bool                                   bWireEnum   = SchemaOrphanValueInternal::findOtherWireEnum( targetTypeName, wireTypeName ) != nullptr;
            const SchemaOrphanValueInternal::WireScalar* pWireScalar = SchemaOrphanValueInternal::findWireScalar( wireTypeName );
            const bool                                   bFormatted  = bWireEnum ? SchemaOrphanValueInternal::formatWireEnumToString( pPayload, payloadSize, wireTypeName, context, wireVersion, wireText )
                                                                                 : pWireScalar != nullptr && pWireScalar->_pFormat( pPayload, payloadSize, wireText );
            if ( bFormatted == false )
                return FieldReadResult::FieldFailed;
            return ContainerVisitor::makeFieldResult( SchemaReadUtil::parseTextValueCoerced( value, targetTypeName, wireText, context ) );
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

        // 글 blob → 문자열 · 숫자. 크기가 같은 POD 의 재해석은 하지 않는다(int32 100 이 float32 1.4e-43 이 된다).
        const bool  bTextTarget = SchemaOrphanValueInternal::isStringType( targetTypeName ) || SchemaOrphanValueInternal::isNumericTypeName( targetTypeName );
        string_view blobText;
        if ( bTextTarget && SchemaOrphanValueInternal::readTextBlob( pPayload, payloadSize, blobText ) )
            return ContainerVisitor::makeFieldResult( SchemaReadUtil::parseTextValueCoerced( value, targetTypeName, blobText, context ) );
        return FieldReadResult::FieldFailed;
    }

    FieldReadResult SchemaReadUtil::tryCoercePropertyBinary( const PropertyInfo& prop, const MutableObjectAddress instance, const uint8* pPayload, const size_t payloadSize,
                                                             const SerializeContext& context, const hashed_string& wireTypeName, const BinaryWireVersion wireVersion )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return FieldReadResult::FieldFailed;
        if ( prop._bIsBitField == SW_TRUE )
        {
            // 비트필드는 주소를 가질 수 없어 임시 bool 에 옮기고 그 비트만 쓴다. 실패하면 비트는 그대로다.
            bool                  bValue = prop.getValue<bool>( pInstance );
            const FieldReadResult result = SchemaReadUtil::tryCoerceBinaryPayload( MutableValueAddress{ &bValue }, hashed_string( "bool" ), pPayload, payloadSize, context, wireTypeName, wireVersion );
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
        return SchemaReadUtil::tryCoerceBinaryPayload( MutableValueAddress{ pValue }, prop._typeName, pPayload, payloadSize, context, wireTypeName, wireVersion );
    }

    bool SchemaReadUtil::applyPropertyTextCoerced( const PropertyInfo& prop, const MutableObjectAddress instance, const string_view valueString, const SerializeContext& context )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return false;
        if ( prop._bIsBitField == SW_TRUE )
        {
            bool bValue = prop.getValue<bool>( pInstance );
            if ( SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ &bValue }, hashed_string( "bool" ), valueString, context ) == false )
                return false;
            prop.setValue<bool>( pInstance, bValue );
            return true;
        }
        void* const pValue = prop.getRawPointer( pInstance );
        return pValue != nullptr && SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ pValue }, prop._typeName, prop.findValueBinding(), valueString, context );
    }

    bool SchemaReadUtil::parseTextValueCoerced( MutableValueAddress value, const hashed_string& typeName, string_view valueString,
                                                const SerializeContext& context )
    {
        return SchemaReadUtil::parseTextValueCoerced( value, typeName, nullptr, valueString, context );
    }

    bool SchemaReadUtil::parseTextValueCoerced( MutableValueAddress value, const hashed_string& typeName, const ReflectValueBinding* pBinding, string_view valueString,
                                                const SerializeContext& context )
    {
        void* const pValuePointer = value.get();
        if ( pValuePointer == nullptr )
            return false;

        const string_view stripped = StringUtil::trimQuotes( valueString );
        // 글 처리기가 거절한 긴 글을 아래 "그대로 담기" 가 받지 않게 먼저 거른다(오류는 여기서 한 번만 남는다).
        if ( SchemaOrphanValueInternal::isStringType( typeName ) && ValueSerializer::allowsTextField( stripped ) == false )
            return false;
        if ( ValueSerializer::parseTextValue( value, typeName, valueString, context, pBinding ) )
            return true;
        const bool bQuoted = stripped.data() != valueString.data() || stripped.size() != valueString.size();
        if ( bQuoted && ValueSerializer::parseTextValue( value, typeName, stripped, context, pBinding ) )
            return true;

        // 숫자로 기록된 값 → 문자열. 대상이 문자열 타입이면 텍스트를 그대로 담는다.
        if ( SchemaOrphanValueInternal::isStringType( typeName ) )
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

    bool SchemaReadUtil::finishVersionedRead( uint32 fromVersion, uint32 currentVersion, const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& orphans,
                                              SchemaOrphanPolicy orphanPolicy )
    {
        if ( fromVersion != currentVersion )
        {
            SW_LOG_ERROR_ID( "Schema.VersionMismatch", "(%#) schema version %# does not match the supported %# - rewrite the data (no migration before the first release) (%# orphans: %#)",
                             typeInfo._name.c_str(), fromVersion, currentVersion, static_cast<uint32>( orphans.size() ),
                             orphans.empty() ? string{} : orphans[0].getDisplayName() );
            return false;
        }
        if ( orphanPolicy == SchemaOrphanPolicy::Reject && orphans.empty() == false )
        {
            SW_LOG_ERROR_ID( "Schema.OrphansRejected", "(%#) schema version %# has %# unknown or unreadable field(s) and the format rejects them (first: %#) - rewrite the data (no migration before the first release)",
                             typeInfo._name.c_str(), fromVersion, static_cast<uint32>( orphans.size() ), orphans[0].getDisplayName() );
            return false;
        }
        // 받아 주는 로드다(JSON, XML 의 Ignore 정책, 또는 orphan 이 없다). orphan 은 모두 버려진다.
        SchemaOrphanValueInternal::warnDroppedOrphans( typeInfo, orphans );
        return true;
    }

    bool SchemaReadUtil::runVersionedDeserialize( const uint32 streamVersion, const MutableObjectAddress instance, const TypeInfo& typeInfo,
                                                  uint32 currentVersion, SchemaVersionSource versionSource, SchemaOrphanPolicy orphanPolicy,
                                                  const SoftDeserializeFunction& softDeserialize )
    {
        if ( softDeserialize.isBound() == false )
            return false;

        vector<SchemaOrphanValue> orphans;
        const bool                bStreamVersion = versionSource == SchemaVersionSource::Stream;
        // 스트림 판은 본문 앞에서 이미 안다 — 다른 판이면 본문을 읽기 전에 거절해 대상 객체를 건드리지 않는다(읽고 나서 거절하면 거절한 값이 객체에 남았다).
        // 언리얼이 패키지 요약의 버전을 보고 로드를 거절하는 것과 같은 자리다. 본문 안 판(JSON · XML)은 본문과 함께 읽혀 이 앞검사가 없다.
        if ( bStreamVersion && streamVersion != currentVersion )
            return SchemaReadUtil::finishVersionedRead( streamVersion, currentVersion, typeInfo, orphans, orphanPolicy );

        uint32 softVersion{ 0 };
        if ( softDeserialize( instance, typeInfo, orphans, softVersion ) == false )
            return false;

        // 포맷마다 갈리는 한 줄은 orphan 정책이다. 텍스트는 orphan 을 버리고 통과시키고, 바이너리는 거절한다(`SchemaOrphanPolicy` 의 계약).
        return SchemaReadUtil::finishVersionedRead( bStreamVersion ? streamVersion : softVersion, currentVersion, typeInfo, orphans, orphanPolicy );
    }

    SerializeRead SchemaReadUtil::runPayloadVersionedRead( const MutableObjectAddress instance, const TypeInfo& typeInfo, const SerializeReadParams& params, const PayloadSoftReadFunction& softRead )
    {
        SerializeReadResult      softResult{ SerializeReadResult::NotParsed };
        uint32                   readVersion{ 0 };
        const SchemaOrphanPolicy orphanPolicy = params.getStrictness() == ReadStrictness::Soft ? SchemaOrphanPolicy::Ignore : SchemaOrphanPolicy::Reject;
        const bool               bRead        = SchemaReadUtil::runVersionedDeserialize(
            0, instance, typeInfo, params.getExpectedVersion(), SchemaVersionSource::Payload, orphanPolicy,
            SW_DELEGATE_LAMBDA( SoftDeserializeFunction,
                                [&]( const MutableObjectAddress target, const TypeInfo& targetType, vector<SchemaOrphanValue>& orphans, uint32& outSoftVersion ) -> bool
        {
            softResult  = softRead( target, targetType, orphans, outSoftVersion );
            readVersion = outSoftVersion;
            return softResult == SerializeReadResult::Read;
        } ) );
        if ( bRead )
            return { SerializeReadResult::Read, readVersion };
        if ( softResult == SerializeReadResult::NotParsed )
            return { softResult, readVersion };
        return { readVersion != params.getExpectedVersion() ? SerializeReadResult::VersionMismatch : SerializeReadResult::Rejected, readVersion };
    }

    string SchemaOrphanValue::getDisplayName() const
    {
        if ( _writtenName.empty() == false )
            return _writtenName;
        if ( _name.empty() == false )
            return string( _name.c_str() );
        StringBuilder<constant::buffer::kMax64> shownText;
        shownText.appendFormat( "#%#", _nameHash );
        return shownText.toString();
    }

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

    SchemaOrphanValue SchemaOrphanValue::makeUnreadableText( const PropertyInfo& prop, const SerializeContext& context, string text )
    {
        // orphan 글은 오류 로그(`Serialization.OrphanValue`)와 다시 쓰기로 나가므로 비밀을 품은 칸은 값을 싣지 않는다.
        // 구조체 칸 · 구조체 원소까지 본다. 안쪽 칸 하나를 못 읽어 칸째 orphan 이 되면 원문에 같은 구조체의 비밀이 함께 든다.
        SchemaOrphanValue orphan;
        orphan._name     = prop._name;
        orphan._nameHash = prop.getNameHash();
        if ( SecretTypeUtil::hasSecret( prop, context ) )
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

    SchemaOrphanValue SchemaOrphanValue::makeBinary( const hashed_string& name, const uint32 nameHash, const uint32 wireTypeHash, const uint8* pBytes, const uint32 byteCount,
                                                     const BinaryWireVersion wireVersion )
    {
        SchemaOrphanValue orphan;
        orphan._name         = name;
        orphan._nameHash     = nameHash != 0 ? nameHash : name.getHash();
        orphan._wireTypeHash = wireTypeHash;
        orphan._wireVersion  = wireVersion;
        orphan._binary       = SecretBytes( pBytes, byteCount );
        return orphan;
    }
} // namespace sw

#include "SchemaOrphanValue.cpp.gen.inl"
