#include "pch.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief 칸 갈래마다의 판정과 글 읽기 · 쓰기입니다. 갈래를 더하면 여기 한 줄을 더하고, 빠지면 컴파일되지 않습니다. */
    struct PropertySerializer::FieldOps
    {
        struct Row
        {
            bool ( *_isMatch )( const PropertyInfo& prop ); ///< 이 갈래인가. 열거 차례로 물어 처음 맞는 갈래가 칸의 것이다
            bool ( *_readText )( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& context );
            string ( *_formatText )( const PropertyInfo& prop, const void* pInstance, const SerializeContext& context );
            uint8 _bFieldText; ///< 글을 값 형식이 아니라 칸의 규칙(비트 · `Units`)이 정한다(`usesFieldText`)
        };

        static bool isBitField( const PropertyInfo& prop ) { return prop._bIsBitField == SW_TRUE; }

        static bool readBitFieldText( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& )
        {
            bool bValue = false;
            return StringUtil::tryParseBool( text, bValue ) && prop.writeBitFieldSilently( pInstance, bValue );
        }

        static string formatBitFieldText( const PropertyInfo& prop, const void* pInstance, const SerializeContext& ) { return prop.getValue<bool>( pInstance ) ? "true" : "false"; }

        static bool isOptional( const PropertyInfo& prop ) { return findOptional( prop ) != nullptr; }

        static bool readOptionalText( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& context )
        {
            const ISequenceContainerWrapper* const pOptional  = findOptional( prop );
            void* const                            pContainer = prop.getRawPointer( pInstance );
            if ( pContainer == nullptr )
                return false;
            pOptional->clear( pContainer );
            pOptional->addDefaultElement( pContainer );
            void* const pElement = pOptional->getElement( pContainer, 0 );
            const bool  bRead    = prop.getDurationKeyUnit() != 0
                                     ? readKeyUnitDuration( prop, MutableValueAddress{ pElement }, text )
                                     : ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._container._elementTypeName, text, context, prop.findElementBinding() );
            if ( bRead == false )
                pOptional->clear( pContainer ); // 읽지 못한 글은 값이 아니다 — 기본값으로 채운 원소를 남기지 않는다
            return bRead;
        }

        static string formatOptionalText( const PropertyInfo& prop, const void* pInstance, const SerializeContext& context )
        {
            const void* const pValue = prop.getRawPointer( pInstance );
            if ( pValue == nullptr )
                return {};
            const ISequenceContainerWrapper* const pOptional = findOptional( prop );
            const void* const                      pElement  = pOptional->getSize( pValue ) != 0 ? pOptional->getElementConst( pValue, 0 ) : nullptr;
            if ( pElement == nullptr )
                return {};
            return prop.getDurationKeyUnit() != 0 ? formatKeyUnitDuration( prop, ValueAddress{ pElement } )
                                                  : ValueSerializer::formatValueText( ValueAddress{ pElement }, prop._container._elementTypeName, context, prop.findElementBinding() );
        }

        static bool isContainer( const PropertyInfo& prop ) { return prop._bIsContainer == SW_TRUE && prop.hasContainerWrapper(); }

        static bool readContainerText( const PropertyInfo&, void*, string_view, const SerializeContext& ) { return false; }

        static string formatContainerText( const PropertyInfo& prop, const void* pInstance, const SerializeContext& )
        {
            const void* const pValue = prop.getRawPointer( pInstance );
            if ( pValue == nullptr )
                return {};
            StringBuilder<constant::buffer::kMax64> text;
            text.appendFormat( "[%#]", static_cast<uint64>( prop._container._pWrapper->getSize( pValue ) ) );
            return text.toString();
        }

        /** @brief 칸 하나(컨테이너 아님)가 시간 길이인지 봅니다. 단위는 칸 메타데이터의 `Units` 다(`PropertyInfo::getDurationKeyUnit`). */
        static bool isKeyUnitDuration( const PropertyInfo& prop ) { return prop._bIsContainer == SW_FALSE && prop.getDurationKeyUnit() != 0; }

        static bool readDurationText( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& ) { return readKeyUnitDuration( prop, MutableObjectAddress{ pInstance }, text ); }

        static string formatDurationText( const PropertyInfo& prop, const void* pInstance, const SerializeContext& ) { return formatKeyUnitDuration( prop, ObjectAddress{ pInstance } ); }

        static bool isValue( const PropertyInfo& ) { return true; }

        static bool readValueText( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& context )
        {
            // 래퍼 없는 컨테이너도 이 갈래로 온다 — 글 하나로 읽지 않는다.
            void* const pValue = prop._bIsContainer == SW_FALSE ? prop.getRawPointer( pInstance ) : nullptr;
            return pValue != nullptr && ValueSerializer::parseTextValue( MutableValueAddress{ pValue }, prop._typeName, text, context, prop.findValueBinding() );
        }

        static string formatValueText( const PropertyInfo& prop, const void* pInstance, const SerializeContext& context )
        {
            const void* const pValue = prop.getRawPointer( pInstance );
            return pValue != nullptr ? ValueSerializer::formatValueText( ValueAddress{ pValue }, prop._typeName, context, prop.findValueBinding() ) : string{};
        }

        static const Row& getRow( PropertyFieldCategory category )
        {
            using Category                                                 = PropertyFieldCategory;
            static constexpr EnumArray<PropertyFieldCategory, Row> kArrRow = EnumArray<PropertyFieldCategory, Row>::makeKeyed( {
                {       Category::BitField,        { &FieldOps::isBitField, &FieldOps::readBitFieldText, &FieldOps::formatBitFieldText, SW_TRUE }},
                {       Category::Optional,       { &FieldOps::isOptional, &FieldOps::readOptionalText, &FieldOps::formatOptionalText, SW_FALSE }},
                {      Category::Container,    { &FieldOps::isContainer, &FieldOps::readContainerText, &FieldOps::formatContainerText, SW_FALSE }},
                {Category::KeyUnitDuration, { &FieldOps::isKeyUnitDuration, &FieldOps::readDurationText, &FieldOps::formatDurationText, SW_TRUE }},
                {          Category::Value,                { &FieldOps::isValue, &FieldOps::readValueText, &FieldOps::formatValueText, SW_FALSE }},
            } );
            return kArrRow[category];
        }
    };

    PropertyValueComparer::PropertyValueComparer( const PropertyInfo& prop, const SerializeContext& context )
        : _prop{ prop }
        , _context{ context }
        , _pSequence{ nullptr }
        , _value{}
        , _bValuePlanned{ SW_FALSE }
    {
        if ( prop._bIsBitField == SW_TRUE )
            return;
        if ( prop._bIsContainer != SW_TRUE || prop.hasContainerWrapper() == false )
        {
            _value = makePlan( prop._typeName, prop.findValueBinding() );
            return;
        }
        const NestedContainerInfo& shape         = prop._container;
        const bool                 bValueElement = shape._pElementNested == nullptr && ValueSerializer::isOwnedPointerElementType( shape._elementTypeName ) == false;
        _pSequence                               = bValueElement ? shape._pWrapper->asSequence() : nullptr;
    }

    bool PropertyValueComparer::isEqual( ObjectAddress instanceA, ObjectAddress instanceB ) const
    {
        const void* const pInstanceA = instanceA.get();
        const void* const pInstanceB = instanceB.get();
        if ( pInstanceA == nullptr || pInstanceB == nullptr )
            return pInstanceA == pInstanceB;
        if ( _prop._bIsBitField == SW_TRUE )
            return _prop.getValue<bool>( pInstanceA ) == _prop.getValue<bool>( pInstanceB );

        const void* pA = _prop.getRawPointer( pInstanceA );
        const void* pB = _prop.getRawPointer( pInstanceB );
        if ( pA == nullptr || pB == nullptr )
            return pA == pB;
        if ( _prop._bIsContainer == SW_TRUE && _prop.hasContainerWrapper() )
            return isContainerEqual( ValueAddress{ pA }, ValueAddress{ pB } );
        return isValueEqual( ValueAddress{ pA }, ValueAddress{ pB }, _value );
    }

    PropertyValueComparer::ValuePlan PropertyValueComparer::makePlan( const hashed_string& typeName, const ReflectValueBinding* pBinding ) const
    {
        ValuePlan plan{};
        plan._codecs        = ValueSerializer::findValueCodecs( typeName, pBinding, _context );
        plan._pBinding      = pBinding;
        plan._pBinaryWriter = plan._codecs.findBinaryWriter( _context );
        if ( plan._pBinaryWriter != nullptr ) // 처리기가 먼저다(`serializeValueBinary` 와 같은 순서)
            return plan;
        const ReflectValueTypeInfo types     = plan._codecs.resolveTypes( _context );
        const ReflectValueType     valueType = types.classify();
        if ( valueType == ReflectValueType::Enum )
            plan._pEnum = types._pEnum;
        else if ( valueType == ReflectValueType::Struct )
            plan._pStruct = types._pType;
        else if ( plan._codecs.findTextWriter( _context ) != nullptr )
            plan._pTextEqual = _context.findTextEqual( plan._codecs.getHandlerName() );
        return plan;
    }

    /**
     * @details 언리얼 `FProperty::Identical` 처럼 형식이 정한 길로 값을 바로 견준다 — 성분 배치가 정해진 내장 타입(`ReflectBuiltinLayout`, 상태 직렬화 · 상태 해시와 같은 표)은
     *          메모리, 글 · 이름은 철자, 열거형은 값, 반사 구조체는 칸마다, 같음 비교를 등록한 글 처리기 형식(자산 참조 · 카탈로그 키 …)은 그 비교다.
     *          나머지 처리기만 아는 잎(핸들 · 압축 타입 …)은 바이트로 옮겨 견준다.
     */
    bool PropertyValueComparer::isValueEqual( const ValueAddress a, const ValueAddress b, const ValuePlan& plan ) const
    {
        const ReflectValueTypeInfo& types = plan._codecs._types;
        switch ( types._builtinIndex )
        {
            case ReflectBuiltinIndex::kbool:
                return *static_cast<const bool*>( a.get() ) == *static_cast<const bool*>( b.get() );
            case ReflectBuiltinIndex::kstring:
                return *static_cast<const string*>( a.get() ) == *static_cast<const string*>( b.get() );
            case ReflectBuiltinIndex::khashed_string: // `==` 는 대소문자를 무시한다 — 저장하는 글은 철자다
                return static_cast<const hashed_string*>( a.get() )->isEqual( *static_cast<const hashed_string*>( b.get() ), TextCase::Exact );
            default:
                break;
        }
        const bool bPlainMemory = ReflectBuiltinTraitTable::get( types._builtinIndex )._layout != ReflectBuiltinLayout::None && types._pType != nullptr;
        if ( bPlainMemory )
            return Memory::compare( a.get(), b.get(), types._pType->_size ) == 0;
        if ( plan._pEnum != nullptr )
            return plan._pEnum->readValueFromMemory( a.get() ) == plan._pEnum->readValueFromMemory( b.get() );
        if ( plan._pStruct != nullptr )
        {
            const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
            return propertyVisitor.visitProperties( *plan._pStruct, a.get(), [&]( const ReflectVisitConstField& field )
            {
                const bool bSame = PropertySerializer::shouldSerializeProperty( *plan._pStruct, field._property, _context ) == false ||
                                   PropertySerializer::isPropertyValueEqual( field._property, ObjectAddress{ a.get() }, ObjectAddress{ b.get() }, _context );
                return bSame ? ReflectVisitFlow::Continue : ReflectVisitFlow::Stop;
            } );
        }
        if ( plan._pTextEqual != nullptr )
            return ( *plan._pTextEqual )( a.get(), b.get() );
        vector<uint8> bytesA;
        vector<uint8> bytesB;
        if ( plan._pBinaryWriter != nullptr ) // 고른 처리기를 바로 부른다(`serializeValueBinary` 가 이 처리기로 쓰는 바이트와 같다)
        {
            ( *plan._pBinaryWriter )( a.get(), bytesA );
            ( *plan._pBinaryWriter )( b.get(), bytesB );
            return bytesA == bytesB;
        }
        const hashed_string& typeName = plan._codecs._typeName;
        // 바이트로 옮기지 못한 값은 같은지 알 수 없다. 같다고 하면 바뀐 값을 놓치므로 다르다고 본다.
        return ValueSerializer::serializeValueBinary( a, typeName, bytesA, _context, plan._pBinding ) &&
               ValueSerializer::serializeValueBinary( b, typeName, bytesB, _context, plan._pBinding ) && bytesA == bytesB;
    }

    /** @details 값 원소의 시퀀스는 원소마다, 맵 · 중첩 컨테이너 · 소유 포인터 원소는 바이트로 옮겨 견준다. */
    bool PropertyValueComparer::isContainerEqual( const ValueAddress a, const ValueAddress b ) const
    {
        if ( _pSequence == nullptr )
        {
            vector<uint8> bytesA;
            vector<uint8> bytesB;
            return ValueSerializer::serializeNestedContainerBinary( a, _prop._container, bytesA, _context ) &&
                   ValueSerializer::serializeNestedContainerBinary( b, _prop._container, bytesB, _context ) && bytesA == bytesB;
        }
        const size_t elementCount = _pSequence->getSize( a.get() );
        if ( _pSequence->getSize( b.get() ) != elementCount )
            return false;
        // 원소의 처리기는 원소가 처음 있을 때 고른다 — 빈 컨테이너는 크기만 견주면 끝난다(읽기 경로가 칸마다 이 비교를 만든다).
        if ( elementCount > 0 && _bValuePlanned == SW_FALSE )
        {
            const NestedContainerInfo& shape = _prop._container;
            _value                           = makePlan( shape._elementTypeName, shape.findBinding( shape._elementTypeName ) );
            _bValuePlanned                   = SW_TRUE;
        }
        for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
        {
            const ValueAddress elementA{ _pSequence->getElementConst( a.get(), elementIndex ) };
            const ValueAddress elementB{ _pSequence->getElementConst( b.get(), elementIndex ) };
            if ( isValueEqual( elementA, elementB, _value ) == false )
                return false;
        }
        return true;
    }

    void PropertySerializer::reportForbiddenProperty( const TypeInfo& owner, const PropertyInfo& prop )
    {
        SW_LOG_ERROR_ID( "Serialization.RuntimeStateInAuthoring", "%#::%# is PROPERTY( RuntimeState ) but the authoring file writes it - the read fails. Rewrite the file without the field "
                                                                  "(authoring files never hold runtime state).",
                         owner._fullyQualifiedName.c_str(), prop._name.c_str() );
    }

    void PropertySerializer::applyPropertyDefault( const PropertyInfo& prop, MutableObjectAddress instance )
    {
        if ( instance.get() == nullptr )
            return;
        const ISequenceContainerWrapper* const pOptional = findOptional( prop );
        if ( pOptional == nullptr )
            return;
        void* const pContainer = prop.getRawPointer( instance.get() );
        if ( pContainer != nullptr )
            pOptional->clear( pContainer );
    }

    bool PropertySerializer::copyPropertyValue( const PropertyInfo& prop, ObjectAddress sourceInstance, MutableObjectAddress destinationInstance, const SerializeContext& context )
    {
        const void* const pSourceInstance      = sourceInstance.get();
        void* const       pDestinationInstance = destinationInstance.get();
        if ( pSourceInstance == nullptr || pDestinationInstance == nullptr )
            return false;
        if ( prop._bIsBitField == SW_TRUE )
            return prop.writeBitFieldSilently( pDestinationInstance, prop.getValue<bool>( pSourceInstance ) );

        // 같은 컨텍스트로 방금 쓴 바이트다. 쓰기가 다루지 않는 필드(금지된 필드)는 싣지 않으므로 객체째 실패도 이 값의 실패다.
        vector<uint8> bytes;
        return writePropertyBinary( prop, sourceInstance, bytes, context ) &&
               applyPropertyBinary( prop, destinationInstance, bytes.data(), bytes.size(), context ) == FieldReadResult::Read;
    }

    bool PropertySerializer::copyAuthoredProperties( const TypeInfo& type, ObjectAddress sourceInstance, MutableObjectAddress destinationInstance )
    {
        ReflectVisitParams params;
        params._bWithBase = SW_FALSE;
        const ReflectPropertyVisitor propertyVisitor{ params };
        const SerializeContext&      context = SerializeContext::getDefault( SerializePurpose::Snapshot );
        bool                         bCopied = true;
        (void)propertyVisitor.visitProperties( type, sourceInstance.get(), [&]( const ReflectVisitConstField& field )
        {
            const PropertyMetadata& metadata = *field._property._metadata;
            if ( metadata.isAuthored() )
                bCopied = copyPropertyValue( field._property, sourceInstance, destinationInstance, context ) && bCopied;
            return ReflectVisitFlow::Continue;
        } );
        return bCopied;
    }

    bool PropertySerializer::writePropertyBinary( const PropertyInfo& prop, ObjectAddress instance, vector<uint8>& outBytes, const SerializeContext& context )
    {
        const void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return false;
        if ( prop._bIsBitField == SW_TRUE )
        {
            // 비트필드는 주소를 가질 수 없어 값으로 꺼내 bool 로 쓴다. 짝(`applyPropertyBinary`)도 bool 로 읽는다.
            const bool bValue = prop.getValue<bool>( pInstance );
            return ValueSerializer::serializeValueBinary( ValueAddress{ &bValue }, hashed_string( "bool" ), outBytes, context );
        }
        const void* pValue = prop.getRawPointer( pInstance );
        if ( pValue == nullptr )
            return false;
        if ( prop._bIsContainer == SW_TRUE && prop.hasContainerWrapper() )
            return ValueSerializer::serializeNestedContainerBinary( ValueAddress{ pValue }, prop._container, outBytes, context );
        return ValueSerializer::serializeValueBinary( ValueAddress{ pValue }, prop._typeName, outBytes, context, prop.findValueBinding() );
    }

    bool PropertySerializer::isPropertyValueEqual( const PropertyInfo& prop, ObjectAddress instanceA, ObjectAddress instanceB, const SerializeContext& context )
    {
        return PropertyValueComparer( prop, context ).isEqual( instanceA, instanceB );
    }

    bool PropertySerializer::restorePropertyValue( const PropertyInfo& prop, ObjectAddress defaults, MutableObjectAddress instance, const SerializeContext& context )
    {
        if ( canCarryProperty( prop, context ) == false || isPropertyValueEqual( prop, ObjectAddress{ instance.get() }, defaults, context ) )
            return true;
        return copyPropertyValue( prop, defaults, instance, context );
    }

    bool PropertySerializer::applyPropertyText( const PropertyInfo& prop, MutableObjectAddress instance, string_view text, const SerializeContext& context )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return false;
        return FieldOps::getRow( classifyProperty( prop ) )._readText( prop, pInstance, text, context );
    }

    PropertyFieldCategory PropertySerializer::classifyProperty( const PropertyInfo& prop )
    {
        for ( const PropertyFieldCategory category : EnumRange<PropertyFieldCategory>{} )
        {
            if ( FieldOps::getRow( category )._isMatch( prop ) )
                return category;
        }
        return PropertyFieldCategory::Value;
    }

    bool PropertySerializer::usesFieldText( const PropertyInfo& prop )
    {
        const PropertyFieldCategory category = classifyProperty( prop );
        return FieldOps::getRow( category )._bFieldText == SW_TRUE || ( category == PropertyFieldCategory::Optional && prop.getDurationKeyUnit() != 0 );
    }

    bool PropertySerializer::readKeyUnitDuration( const PropertyInfo& prop, MutableObjectAddress instance, string_view numberText )
    {
        return readKeyUnitDuration( prop, MutableValueAddress{ instance.get() != nullptr ? prop.getRawPointer( instance.get() ) : nullptr }, numberText );
    }

    bool PropertySerializer::readKeyUnitDuration( const PropertyInfo& prop, MutableValueAddress value, string_view numberText )
    {
        void* const pValue = value.get();
        float64     number{ 0.0 };
        if ( pValue == nullptr || StringUtil::parseDouble( StringUtil::trim( numberText ), number ) == false )
            return false;
        return prop.writeNumber( ReflectBuiltinOf<Duration>::kIndex, pValue, number );
    }

    string PropertySerializer::formatKeyUnitDuration( const PropertyInfo& prop, ObjectAddress instance )
    {
        return formatKeyUnitDuration( prop, ValueAddress{ instance.get() != nullptr ? prop.getRawPointer( instance.get() ) : nullptr } );
    }

    string PropertySerializer::formatKeyUnitDuration( const PropertyInfo& prop, ValueAddress value )
    {
        const void* const pValue = value.get();
        float64           number{ 0.0 };
        if ( prop.readNumber( ReflectBuiltinOf<Duration>::kIndex, pValue, number ) == false )
            return string();
        constexpr float64                       kExactIntegerLimit = 9007199254740992.0; // 2^53 — 이 안의 정수는 float64 가 정확히 든다
        const bool                              bInteger           = -kExactIntegerLimit < number && number < kExactIntegerLimit && number == static_cast<float64>( static_cast<int64>( number ) );
        StringBuilder<constant::buffer::kMax64> text;
        if ( bInteger )
            text.appendFormat( "%#", static_cast<int64>( number ) );
        else
            text.appendFormat( "%#", number );
        return text.toString();
    }

    FieldReadResult PropertySerializer::applyPropertyBinary( const PropertyInfo& prop, MutableObjectAddress instance, const uint8* pPayload, size_t payloadSize,
                                                             const SerializeContext& context, BinaryWireVersion wireVersion )
    {
        void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return FieldReadResult::FieldFailed;
        size_t offset{ 0 };
        if ( prop._bIsBitField == SW_TRUE )
        {
            // 비트필드는 주소를 가질 수 없어 값으로 읽고 setter 로 넣는다. bool 은 객체째 실패를 알 수 없으므로 실패는 이 필드의 것이다.
            bool       bValue = false;
            const bool bRead  = ValueSerializer::deserializeValueBinary( MutableValueAddress{ &bValue }, hashed_string( "bool" ), pPayload, payloadSize, offset, context, wireVersion ) ==
                                FieldReadResult::Read;
            if ( bRead == false || offset != payloadSize )
                return FieldReadResult::FieldFailed;
            prop.setValue<bool>( pInstance, bValue );
            return FieldReadResult::Read;
        }
        void* pValue = prop.getRawPointer( pInstance );
        if ( pValue == nullptr )
            return FieldReadResult::FieldFailed;
        const FieldReadResult valueResult = ( prop._bIsContainer == SW_TRUE && prop.hasContainerWrapper() )
                                              ? ValueSerializer::deserializeNestedContainerBinary( MutableValueAddress{ pValue }, prop._container, pPayload, payloadSize, offset, context, wireVersion )
                                              : ValueSerializer::deserializeValueBinary( MutableValueAddress{ pValue }, prop._typeName, pPayload, payloadSize, offset, context, wireVersion, prop.findValueBinding() );
        const bool            bLeftover   = valueResult == FieldReadResult::Read && offset != payloadSize;
        return bLeftover ? FieldReadResult::FieldFailed : valueResult;
    }

    const ISequenceContainerWrapper* PropertySerializer::findTextList( const PropertyInfo& prop, const SerializeContext& context )
    {
        const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
        const bool                             bNotList  = pSequence == nullptr || pSequence->isOptional();
        if ( bNotList || ValueSerializer::canCarryValueType( prop._container._elementTypeName, prop.findElementBinding(), context ) == false )
            return nullptr; // optional 은 목록이 아니라 값 하나다(`applyPropertyText`)
        return pSequence;
    }

    const ISequenceContainerWrapper* PropertySerializer::findOptional( const PropertyInfo& prop )
    {
        const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
        return pSequence != nullptr && pSequence->isOptional() ? pSequence : nullptr;
    }

    bool PropertySerializer::isOptionalEmpty( const PropertyInfo& prop, ObjectAddress instance )
    {
        const ISequenceContainerWrapper* const pOptional  = findOptional( prop );
        const void* const                      pContainer = pOptional != nullptr && instance.get() != nullptr ? prop.getRawPointer( instance.get() ) : nullptr;
        return pContainer != nullptr && pOptional->getSize( pContainer ) == 0;
    }

    bool PropertySerializer::canCarryProperty( const PropertyInfo& prop, const SerializeContext& context )
    {
        if ( prop._bIsBitField == SW_TRUE )
            return true;
        if ( prop._bIsContainer == SW_FALSE )
            return ValueSerializer::canCarryValueType( prop._typeName, prop.findValueBinding(), context );
        if ( prop.hasContainerWrapper() == false )
            return false;

        // 원소가 다시 컨테이너면 안으로 내려간다. 소유 포인터 원소는 런타임 팩토리가 타입을 정한다(이름에 `*`).
        for ( const NestedContainerInfo& level : prop._container.getLevels() )
        {
            if ( level._keyTypeName.empty() == false && ValueSerializer::canCarryValueType( level._keyTypeName, level.findBinding( level._keyTypeName ), context ) == false )
                return false;
            if ( level._pElementNested == nullptr )
                return ValueSerializer::isOwnedPointerElementType( level._elementTypeName ) || ValueSerializer::canCarryValueType( level._elementTypeName, level.findBinding( level._elementTypeName ), context );
        }
        return false; // 닿지 않는다: 마지막 단계는 `_pElementNested` 가 비어 위에서 돌아간다
    }

    bool PropertySerializer::isOwnedPointerContainer( const PropertyInfo& prop )
    {
        return prop._bIsContainer == SW_TRUE && ValueSerializer::isOwnedPointerElementType( prop._container._elementTypeName );
    }

    string PropertySerializer::formatPropertyText( const PropertyInfo& prop, ObjectAddress instance, const SerializeContext& context )
    {
        const void* const pInstance = instance.get();
        if ( pInstance == nullptr )
            return {};
        return FieldOps::getRow( classifyProperty( prop ) )._formatText( prop, pInstance, context );
    }

    const PropertyInfo* PropertySerializer::findListKey( const TypeInfo& elementType )
    {
        for ( const PropertyInfo& prop : elementType.getProperties() )
        {
            if ( isListKey( prop ) )
                return &prop;
        }
        return nullptr;
    }

    optional<uint32> PropertySerializer::findPropertyIndexByKey( PropertyListView listProp, string_view keyRaw )
    {
        // 지금 이름을 모두 본 뒤에만 옛 이름(Alias)을 본다. 앞 프로퍼티의 옛 이름이 뒤 프로퍼티의 지금 이름을 가로채지 않는다.
        for ( size_t propIndex = 0; propIndex < listProp.size(); ++propIndex )
        {
            if ( hashed_string::matchesWrittenName( keyRaw, listProp[propIndex]._name.view() ) )
                return static_cast<uint32>( propIndex );
        }
        for ( size_t propIndex = 0; propIndex < listProp.size(); ++propIndex )
        {
            for ( const hashed_string& alias : listProp[propIndex]._listAlias )
            {
                if ( alias.empty() == false && hashed_string::matchesWrittenName( keyRaw, alias.view() ) )
                    return static_cast<uint32>( propIndex );
            }
        }
        return nullopt;
    }

    optional<uint32> PropertySerializer::findPropertyIndexByNameHash( PropertyListView listProp, const uint32 nameHash, const uint32 expectedIndex )
    {
        if ( expectedIndex < listProp.size() && listProp[expectedIndex].getNameHash() == nameHash )
            return expectedIndex;
        return findPropertyIndexByNameHash( listProp, nameHash );
    }

    optional<uint32> PropertySerializer::findPropertyIndexByNameHash( PropertyListView listProp, uint32 nameHash )
    {
        for ( size_t propIndex = 0; propIndex < listProp.size(); ++propIndex )
        {
            if ( listProp[propIndex].getNameHash() == nameHash )
                return static_cast<uint32>( propIndex );
        }
        for ( size_t propIndex = 0; propIndex < listProp.size(); ++propIndex )
        {
            if ( listProp[propIndex].matchesRedirectHash( nameHash ) )
                return static_cast<uint32>( propIndex );
        }
        return nullopt;
    }
} // namespace sw
