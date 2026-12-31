/**
 * @file PropertyInfo.h
 * @brief 프로퍼티 하나의 리플렉션 정보입니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"

#include "Foundation/Reflection/ReflectMetadataBox.h"
#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    // 래퍼는 포인터로만 든다 — 연산을 부르는 TU 가 IContainerWrapper.h 를 읽는다
    struct IContainerWrapper;
    struct ISequenceContainerWrapper;

    /**
     * @brief 컨테이너가 중첩된 프로퍼티의 스키마입니다(`vector&lt;vector&lt;T&gt;&gt;`, `map&lt;K,vector&lt;V&gt;&gt;` 등).
     */
    class ReflectValueBinding;

    struct NestedContainerInfo
    {
        class LevelRange;

        ContainerCategory          _category = ContainerCategory::None;
        hashed_string              _typeName; ///< 컨테이너 TypeInfo 의 이름이다(vector, unordered_map 등)
        hashed_string              _elementTypeName;
        hashed_string              _keyTypeName;
        const IContainerWrapper*   _pWrapper{};       ///< 생성 코드의 정적 래퍼 객체다(상태가 없다 — 모듈의 수명)
        const NestedContainerInfo* _pElementNested{}; ///< 원소나 값이 컨테이너일 때 쓴다. 같은 프로퍼티의 다음 단계(`PropertyInfo::_pListNestedLevel`)다
        /** @brief 프로퍼티 맨 바깥 단계의 원소 · 키 이름에 묶은 사실입니다(`PropertyInfo` 생성자가 채운다). 그 이름의 값에만 쓴다 — 안쪽 단계는 비어 이름으로 찾는다. */
        const ReflectValueBinding* _pElementBinding = nullptr;
        const ReflectValueBinding* _pKeyBinding     = nullptr;

        /** @brief @p typeName 값에 쓸 묶음입니다 — 원소 · 키 이름과 같을 때만(묶음은 이름의 사실이라 같은 이름이면 어느 깊이에나 맞는다). 아니면 nullptr 이고 이름으로 찾는다. */
        const ReflectValueBinding* findBinding( const hashed_string& typeName ) const noexcept
        {
            if ( _pElementBinding != nullptr && typeName == _elementTypeName )
                return _pElementBinding;
            if ( _pKeyBinding != nullptr && typeName == _keyTypeName )
                return _pKeyBinding;
            return nullptr;
        }

        /** @brief 이 단계와 안쪽 단계(`_pElementNested`)를 바깥 → 안 차례로 도는 범위입니다(`for ( const NestedContainerInfo& level : prop._container.getLevels() )`). */
        [[nodiscard]] LevelRange getLevels() const noexcept;
    };

    /**
     * @class LevelRange
     * @brief `NestedContainerInfo::getLevels` 가 돌려주는 단계 범위입니다. `_pElementNested` 사슬을 따라가는 손 루프를 대신한다.
     */
    class NestedContainerInfo::LevelRange
    {
    public:
        class Iterator
        {
        public:
            explicit Iterator( const NestedContainerInfo* pLevel ) noexcept
                : _pLevel{ pLevel } {}
            const NestedContainerInfo& operator*() const noexcept { return *_pLevel; }
            Iterator&                  operator++() noexcept
            {
                _pLevel = _pLevel->_pElementNested;
                return *this;
            }
            /** @brief 끝(`end`)과만 견준다 — 범위 for 문이 쓰는 꼴이다. */
            bool operator!=( const Iterator& ) const noexcept { return _pLevel != nullptr; }

        private:
            const NestedContainerInfo* _pLevel;
        };

        explicit LevelRange( const NestedContainerInfo& first ) noexcept
            : _pFirst{ &first } {}
        Iterator begin() const noexcept { return Iterator{ _pFirst }; }
        Iterator end() const noexcept { return Iterator{ nullptr }; }

    private:
        const NestedContainerInfo* _pFirst;
    };

    inline NestedContainerInfo::LevelRange NestedContainerInfo::getLevels() const noexcept
    {
        return LevelRange{ *this };
    }

    struct DevValueType;
    struct PropertyAllowedRange;
    struct PropertyDesc;
    struct PropertyValueBindings;
    struct ReflectValueTypeInfo;
    enum class ReflectBuiltinIndex : uint8;

    class TypeRegistry;

    /// @brief 프로퍼티 하나의 리플렉션 정보입니다. 오프셋, 타입, 별칭, 컨테이너 래퍼를 담습니다.
    REFLECT( DevReflect )
    struct SW_API PropertyInfo
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 컨테이너 모양의 맨 바깥 단계입니다(종류 · 원소 · 키 형식 이름 · 래퍼 · 원소 · 키 묶음). 안쪽 단계는 `_pElementNested` 가 `_pListNestedLevel` 를 가리킨다.
         * @details 래퍼(`_pWrapper`)는 생성 코드의 정적 `const` 객체(`ContainerWrapperOf`)라 프로퍼티마다 힙에 짓지 않는다. 함수 포인터(`_pRepNotify` 등)와 같이
         *          그 타입을 등록한 모듈의 수명이다. 컨테이너가 아니면 종류가 None 이고 이름 · 래퍼가 비어 있다.
         */
        NestedContainerInfo _container;

        /**
         * @brief 값이 객체 밖에 있을 때 그 주소를 찾는 함수입니다. nullptr 이면 값은 `인스턴스 + _offset` 에 있습니다. 참조를 반환하는 메서드에 `PROPERTY` 를 붙이면 생성됩니다.
         * @details 씬 컴포넌트의 로컬 TRS 가 첫 번째 예다. 값은 트랜스폼 저장소의 슬롯에 있지만 이름(`_localPosition`)은 그대로라서,
         *          직렬화기, 인스펙터, 비교 도구가 코드를 바꾸지 않고 그 위치를 읽고 쓴다.
         */
        PropertyValueAccessor _pValueAccessor;
        /** @brief `RepNotify` 를 부르는 함수입니다. 없으면 nullptr 입니다(`PropertyRoleUtil::callRepNotify`). */
        PropertyRepNotifyFunction _pRepNotify;
        /** @brief 개발 구성 칸(`TypeInfo::_listDevProperty`)의 값 형식 묶음입니다. 개발 화면이 이것으로 값을 걷는다. 일반 칸 · 비트 필드 · 읽을 수 없는 형식은 nullptr 입니다. */
        const DevValueType* _pDevValueType;

        hashed_string _name;
        hashed_string _typeName;
        /**
         * @brief 타입 핸들(`TComponentHandle<T>`)이 가리키는 컴포넌트 타입 `T` 의 이름입니다. 타입 핸들이 아니면 비어 있습니다.
         * @details 값(`_typeName`) 또는 시퀀스 원소(`_container._elementTypeName`)는 타입 없는 `ComponentHandle` 로 기록되고, 대상 타입은 여기에만 있습니다.
         *          파서가 값 하나와 시퀀스 원소만 허용하므로 필드당 하나면 충분합니다.
         */
        hashed_string                        _handleTargetTypeName;
        vector<hashed_string>                _listAlias; ///< `PROPERTY( Alias = … )` 로 적은 다른 키 목록이다. 이름을 바꾸기 전의 키를 적는다
        ReflectMetadataBox<PropertyMetadata> _metadata;  ///< `PROPERTY()` 에 적은 메타데이터(`PropertyMetadata.h`)
        /**
         * @brief 값(`_typeName`) · 원소(`_container._elementTypeName`) · 키(`_container._keyTypeName`) 형식에 묶은 레지스트리 사실입니다(세대마다 한 번 찾는다, `ReflectValueBinding`).
         * @details 직렬화기가 값 · 원소마다 이름으로 처리기 · 열거형 · 구조체를 다시 찾지 않게 한다. 묶음은 이름과 함께 쓴다 — 칸 이름을 바꾼 사본은 다시 묶는다.
         *          서술자로 만든 프로퍼티만 갖고(기본 생성은 없다 — 이름으로 찾는다), 사본끼리 나눈다.
         */
        shared_ptr<PropertyValueBindings> _pValueBindings;
        /** @brief 맨 바깥 단계(`_container`) 안쪽의 중첩 단계들입니다(바깥 → 안). 서술자(`NestedContainerDesc`)에서 짓고 사본끼리 나눈다 — 단계의 `_pElementNested` 가 이 목록의 다음 원소를 가리킨다. */
        shared_ptr<const vector<NestedContainerInfo>> _pListNestedLevel;

        uint32 _bitOffset;
        uint8  _bIsContainer : 1;
        uint8  _bIsBitField  : 1;
        /** @brief `PROPERTY( Name = … )` 로 직접 적은 이름입니다. 직렬화 키는 `_name` 그대로이고 앞 밑줄 규칙(`ReflectionNameUtil::makePropertyAttributeName`)을 거치지 않는다. */
        uint8                  _bExactName    : 1;
        [[maybe_unused]] uint8 _reservedFlags : 5;

        /** @brief 오프셋 0, 컨테이너가 아닌 상태로 만듭니다. */
        PropertyInfo() noexcept;

        /** @brief 이름, 타입, 오프셋으로 프로퍼티를 채웁니다. 나머지 칸은 기본 생성과 같다. */
        PropertyInfo( const hashed_string& name, const hashed_string& typeName, size_t offset,
                      bool bIsContainer = false, ContainerCategory containerCategory = ContainerCategory::None,
                      const hashed_string& elementTypeName = {}, const hashed_string& keyTypeName = {},
                      const IContainerWrapper* pContainerWrapper = nullptr );

        /** @brief 생성 코드의 서술자 한 줄(`PropertyDesc`)로 채웁니다. 비트필드면 이 구성의 레이아웃에서 자리를 찾습니다(`resolveBitField`). */
        explicit PropertyInfo( const PropertyDesc& desc );

        /**
         * @brief 이름 해시를 반환합니다. 해시는 intern 항목에 이미 있다(`hashed_string::getHash`, 락 없는 O(1)).
         * @details 예전에는 `mutable` 칸에 지연 캐시했다 — 이름을 나중에 바꾸는 곳(인스펙터의 원소 프로퍼티)이 낡은 해시를 남길 수 있었고, 잠금 없는 지연 쓰기였다.
         */
        uint32 getNameHash() const noexcept { return _name.empty() ? 0u : _name.getHash(); }

        /** @brief 변경 알림(`onPropertyChanged`)에 넘기는 이름입니다. */
        PropertyName getPropertyName() const;

        /**
         * @brief 속성으로 읽는 문서(`XMLFields` · JSON 키)에서 이 칸의 이름입니다. 직접 적은 `Name` 은 그대로, C++ 이름은 앞의 `_` · 불리언 `b` 를 뗍니다.
         * @details 대소문자를 가리지 않고 맞추므로 두 칸의 이 이름이 겹치면 안 됩니다(한 타입 안은 파서가, 기반 칸과는 등록이 막는다).
         */
        string getAttributeName() const;

        /**
         * @brief 옛 이름(`PROPERTY( Alias = … )`) 중 하나의 해시와 일치하면 true 입니다. 지금 이름은 보지 않습니다.
         * @details 태그 스트림 읽기는 모든 프로퍼티의 지금 이름을 먼저 보고, 없을 때만 이것을 봅니다(`PropertySerializer::findPropertyIndexByNameHash`).
         */
        bool matchesRedirectHash( const uint32 oldNameHash ) const noexcept
        {
            return ContainerUtil::containsIf( _listAlias, [&]( const hashed_string& alias )
            { return alias.empty() == false && alias.getHash() == oldNameHash; } );
        }

        /**
         * @brief 데이터에 적힌 글 @p text 가 지금 이름이나 옛 이름(`PROPERTY( Alias = … )`)과 같은 이름이면 true 입니다.
         * @details XML · JSON 의 태그 · 속성 이름을 프로퍼티에 맞출 때 쓴다. 규칙은 이름 해시와 같이 대소문자 무시이고(`hashed_string::matchesWrittenName`),
         *          대소문자만 다른 철자는 받되 경고를 남긴다.
         */
        bool matchesNameText( string_view text ) const
        {
            if ( hashed_string::matchesWrittenName( text, _name.view() ) )
                return true;
            return ContainerUtil::containsIf( _listAlias, [&]( const hashed_string& alias )
            { return alias.empty() == false && hashed_string::matchesWrittenName( text, alias.view() ); } );
        }

        /** @brief 이름이나 별칭과 일치하면 true 입니다. */
        bool matchesName( const hashed_string& nameOrAlias ) const
        {
            if ( _name == nameOrAlias )
                return true;
            if ( _listAlias.empty() )
                return false;
            return VectorUtil::contains( _listAlias, nameOrAlias );
        }

        /** @brief 이 프로퍼티가 직렬화 가능한 컨테이너 래퍼를 가지고 있는지 반환합니다. */
        bool hasContainerWrapper() const noexcept
        {
            return _container._pWrapper != nullptr;
        }

        /** @brief 값 · 원소 · 키 형식에 묶은 사실입니다. 묶음이 없으면(기본 생성) nullptr 이고 부르는 쪽은 이름으로 찾는다. */
        const ReflectValueBinding* findValueBinding() const noexcept;
        const ReflectValueBinding* findElementBinding() const noexcept;
        /** @brief 상태 칸의 값(컨테이너면 원소)을 싣는 함수입니다. 값 형식이 자기 코덱을 낼 때만 있다(`StateIO::findStateValue`) — 내장 · 열거 · 반사 구조체는 nullptr 이다. */
        StateValueFunction findStateValue() const noexcept;
        /**
         * @brief 값(`_typeName`) · 원소(`_container._elementTypeName`) 형식의 레지스트리 사실(형식 · 열거형 · 내장형 자리)입니다. 값마다 이름으로 형식을 찾는 자리가 이것 하나를 쓴다.
         * @details 엔진 레지스트리면 세대 묶음에서 원자 읽기로 답한다(이름 해시 조회 · 공유 잠금이 없다). 묶음이 없거나(기본 생성) 레지스트리를 따로 준 자리는 이름으로 찾는다 —
         *          묶음은 엔진 레지스트리의 사실이다. 언리얼 `FStructProperty::Struct` · `FEnumProperty::Enum` 처럼 프로퍼티가 풀린 형식을 들고 있는 자리다.
         */
        ReflectValueTypeInfo resolveValueTypes( const TypeRegistry& registry ) const;
        ReflectValueTypeInfo resolveElementTypes( const TypeRegistry& registry ) const;

        /** @brief 원소가 컨테이너가 아닌(평평한) 시퀀스 래퍼입니다. 컨테이너가 아니거나 맵 · 집합 · 중첩 시퀀스면 nullptr 입니다. */
        const ISequenceContainerWrapper* findFlatSequence() const;
        /**
         * @brief 상태 직렬화 · 상태 해시가 원소 차례대로 싣는 시퀀스 래퍼입니다 — 중첩이 아니고, 원소를 제자리에서 쓰는(차례가 정해진) 시퀀스.
         *        컨테이너가 아니거나 그 밖(맵 · 집합 · 중첩)이면 nullptr 입니다.
         * @details 표(`ReflectBuiltins.xxx` CONTAINER 줄)의 State 역할과 같은 판정이다 — 생성 코드가 래퍼 형식과 역할을 컴파일 때 대조한다(`ContainerWrapperOf::matchesTable`).
         *          `StateIO::reflected` 와 `Component::hashCombineState` 가 이 하나로 가른다.
         */
        const ISequenceContainerWrapper* findStateSequence() const;

        /** @brief 인스턴스의 프로퍼티 값을 읽습니다(비트필드 지원). */
        template <typename T, typename ObjectType>
        T getValue( const ObjectType* pInstance ) const
        {
            if ( _bIsBitField == SW_TRUE )
            {
                const uint8* pByte   = reinterpret_cast<const uint8*>( pInstance ) + _offset;
                const bool   bBitSet = ( ( *pByte & _bitMask ) != 0 );
                if constexpr ( std::is_same_v<T, bool> )
                    return bBitSet;
                else if constexpr ( std::is_constructible_v<T, int> )
                    return static_cast<T>( bBitSet ? 1 : 0 );
            }

            const T* pPointer = static_cast<const T*>( getRawPointer( static_cast<const void*>( pInstance ) ) );
            return *pPointer;
        }

        /** @brief 인스턴스의 프로퍼티 값을 씁니다(비트필드 지원). 같은 값이면 쓰지 않습니다. */
        template <typename T, typename ObjectType>
        void setValue( ObjectType* pInstance, const T& newValue ) const
        {
            if ( _bIsBitField == SW_TRUE )
            {
                uint8* pByte   = reinterpret_cast<uint8*>( pInstance ) + _offset;
                bool   bBitSet = false;
                // 비트필드는 1비트 불리언 플래그뿐이다. 구조체 타입(float3 등)으로 부르면 이 분기에 닿지 않지만 컴파일은 되어야 한다.
                // `static_cast<T>( 0 )` 은 구조체에서 컴파일되지 않으므로 bool 일 때만 쓴다.
                if constexpr ( std::is_same_v<T, bool> )
                    bBitSet = newValue;
                else if constexpr ( std::is_same_v<T, float32> )
                    bBitSet = ( MathUtil::isNearlyEqual( newValue, 0.0f ) == false );
                else if constexpr ( std::is_same_v<T, float64> )
                    bBitSet = ( MathUtil::isNearlyEqual( newValue, 0.0 ) == false );
                else if constexpr ( std::is_arithmetic_v<T> || std::is_enum_v<T> )
                    bBitSet = ( newValue != static_cast<T>( 0 ) );
                else
                    return;

                if ( bBitSet )
                    *pByte |= _bitMask;
                else
                    *pByte &= static_cast<uint8>( ~_bitMask );
                return;
            }

            T* pPointer = static_cast<T*>( getRawPointer( static_cast<void*>( pInstance ) ) );
            if constexpr ( std::is_same_v<T, float32> || std::is_same_v<T, float64> )
            {
                if ( MathUtil::isNearlyEqual( *pPointer, newValue ) )
                    return;
            }
            else if ( *pPointer == newValue )
            {
                return;
            }

            *pPointer = newValue;
        }

        /**
         * @brief 프로퍼티 값의 포인터입니다. 비트필드는 nullptr 입니다. 위치는 `getRawPointer` 가 정합니다.
         * @details 깃발은 bool 이든 비트필드든 `getValue<bool>` · `setValue` 로 읽고 쓴다. bool 포인터로 받으면 비트필드로 옮긴 칸에서 nullptr 를 밟으므로 막는다.
         *          형식을 정해 받는 쪽은 곧바로 역참조하니 비트필드면 단언한다. `void` 로 받는 쪽만 nullptr 를 보고 거른다.
         */
        template <typename T>
        T* getValuePointer( void* pInstance ) const
        {
            static_assert( std::is_same_v<std::remove_cv_t<T>, bool> == false, "flag fields can be bit fields - use getValue<bool> / setValue<bool>" );
            if constexpr ( std::is_void_v<T> == false )
                SW_ASSERT( _bIsBitField == SW_FALSE && "bit field has no address - use getValue / setValue" );
            return static_cast<T*>( getRawPointer( pInstance ) );
        }

        /** @brief 프로퍼티 값의 포인터입니다. 비트필드는 nullptr 입니다. 막는 형식은 위 판과 같습니다. */
        template <typename T>
        const T* getValuePointer( const void* pInstance ) const
        {
            static_assert( std::is_same_v<std::remove_cv_t<T>, bool> == false, "flag fields can be bit fields - use getValue<bool> / setValue<bool>" );
            if constexpr ( std::is_void_v<T> == false )
                SW_ASSERT( _bIsBitField == SW_FALSE && "bit field has no address - use getValue / setValue" );
            return static_cast<const T*>( getRawPointer( pInstance ) );
        }

        /** @brief 값이 객체 밖에 있으면(`_pValueAccessor`) true 입니다. 이런 프로퍼티의 오프셋은 0 이고 의미가 없습니다. */
        bool hasValueAccessor() const noexcept { return _pValueAccessor != nullptr; }

        /**
         * @brief 인스턴스 기준 프로퍼티 값의 원시 메모리 시작 포인터를 반환합니다. 비트필드는 nullptr 입니다.
         * @details 보통은 `인스턴스 + _offset` 이다. 값이 객체 밖에 있는 프로퍼티는 `_pValueAccessor` 가 찾은 주소다.
         *          `getValue`, `setValue`, `getValuePointer`, 직렬화기는 모두 이 함수를 거쳐 값에 접근한다.
         *          비트필드는 주소가 없습니다. 포함 바이트의 주소를 반환하면 그 바이트를 쓰는 과정에서 다른 비트필드까지 덮을 수 있으므로,
         *          비트필드는 `getValue` · `setValue` 로 읽고 씁니다.
         */
        [[nodiscard]] void* getRawPointer( void* pInstance ) const noexcept
        {
            if ( _bIsBitField == SW_TRUE )
                return nullptr;
            if ( _pValueAccessor != nullptr )
                return _pValueAccessor( pInstance );
            return reinterpret_cast<utf8*>( pInstance ) + _offset;
        }

        /** @brief 인스턴스 기준 프로퍼티 값의 원시 메모리 const 시작 포인터를 반환합니다. 비트필드는 nullptr 입니다. */
        [[nodiscard]] const void* getRawPointer( const void* pInstance ) const noexcept
        {
            if ( _bIsBitField == SW_TRUE )
                return nullptr;
            if ( _pValueAccessor != nullptr )
                return _pValueAccessor( const_cast<void*>( pInstance ) );
            return reinterpret_cast<const utf8*>( pInstance ) + _offset;
        }

        /** @brief 커스텀 메타데이터 태그를 조회합니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;

        // ------------------------------------------------------------------------------
        // 수로 읽고 쓰기 — 칸 이름 없이 값을 수로 다루는 길(범위 검사 · 인스펙터 · 값 트랙 · UI 바인딩 · 감시 값 · JSON · XML)이 모두 이것을 쓴다.
        // 시간 길이(`Duration`) 칸은 `PROPERTY( Units = … )` 로 선언한 단위로 센 수다. Min · Max 와 데이터 글이 그 단위로 적히기 때문이다(언리얼 `ForceUnits` 처럼 단위는 칸의 사실이다).
        // ------------------------------------------------------------------------------
        /**
         * @brief 시간 길이 칸(값 · 시퀀스 원소)의 한 단위 나노초입니다. 선언한 단위(`PropertyMetadata::_unit`)에서 읽는다. 시간 길이 칸이 아니면 0 입니다.
         * @details 칸에 들고 있지 않고 메타데이터에서 구한다. 원소 프로퍼티 사본(`PropertyGridLayout::makeElementProperty`)도 메타데이터만 옮기면 같은 단위가 된다.
         */
        [[nodiscard]] int64 getDurationKeyUnit() const noexcept;
        /** @brief 이 칸의 값 · 원소(@p builtinIndex 형식)가 수로 읽히면 true 입니다 — Number 갈래이거나 단위가 정해진 시간 길이. */
        [[nodiscard]] bool isNumber( ReflectBuiltinIndex builtinIndex ) const;
        /**
         * @brief 이 칸의 값 · 원소 주소 @p pValue(@p builtinIndex 형식)를 수로 읽습니다. Number 갈래는 `ReflectBuiltinInfo::readNumber` 그대로이고, 시간 길이는 칸 단위로 센 수입니다.
         * @return 수가 아니거나 @p pValue 가 nullptr 이면 false(@p outValue 는 그대로)
         */
        [[nodiscard]] bool readNumber( ReflectBuiltinIndex builtinIndex, const void* pValue, float64& outValue ) const;
        /**
         * @brief 객체 @p pInstance 에서 이 칸 값(@p builtinIndex 형식)을 수로 읽습니다. 수 · 시간 길이는 `readNumber`, bool 은 0/1, 비트필드 깃발도 0/1 입니다.
         * @details 비트필드는 값 주소가 없어 `readNumber` 로는 못 읽는다. 객체에서 칸 하나를 수로 보는 길(자동화 · 에디터 감시 값, 시퀀서 값 트랙)은 이 함수로 읽는다.
         * @return 수 · bool 이 아니거나 @p pInstance 가 nullptr 이면 false(@p outValue 는 그대로)
         */
        [[nodiscard]] bool readObjectNumber( ReflectBuiltinIndex builtinIndex, const void* pInstance, float64& outValue ) const;
        /**
         * @brief 수 @p value 를 객체 @p pInstance 의 이 칸(@p builtinIndex 형식)에 씁니다. `readObjectNumber` 의 짝이라 bool · 비트필드 깃발은 0 이 아니면 켠다.
         * @return 수 · bool 이 아니거나, 그 형식이 담지 못하는 값이거나, @p pInstance 가 nullptr 이면 false
         */
        [[nodiscard]] bool writeObjectNumber( ReflectBuiltinIndex builtinIndex, void* pInstance, float64 value ) const;
        /**
         * @brief 수 @p value 를 이 칸의 값 · 원소 주소 @p pValue 에 씁니다. 시간 길이는 칸 단위로 센 수를 가장 가까운 나노초로 바꾼다.
         * @return 수가 아니거나 그 형식이 담지 못하는 값이면 false(@p pValue 는 그대로)
         */
        [[nodiscard]] bool writeNumber( ReflectBuiltinIndex builtinIndex, void* pValue, float64 value ) const;

        /** @brief 이 칸의 허용 범위입니다(`PropertyMetadata::computeAllowedRange`). 시간 길이 칸의 숫자 경계는 적은 글의 값으로 되살립니다. */
        [[nodiscard]] PropertyAllowedRange computeAllowedRange( const void* pOwner ) const noexcept;

        /** @brief 범위(Min · Max)와 견주는 성분 수의 상한입니다(float4 · quaternion). */
        static constexpr uint8 kMaxRangeComponentCount = 4;
        /**
         * @brief 범위 검사(Min · Max)가 @p builtinIndex 형식 값에서 견주는 성분 수입니다. 읽지 못하는 형식이면 0 입니다.
         * @details 수(`isNumber`)는 1, 시각(Layout ticks)은 틱 수 하나, 벡터 · 쿼터니언 · int2(Layout f32 · i32, 4 성분 이하)는 성분마다 같은 경계로 본다(레이아웃 스키마 · 인스펙터와 같다).
         *          오일러 회전은 메모리가 라디안이고 경계는 도라서 읽지 않는다.
         */
        [[nodiscard]] uint8 getRangeComponentCount( ReflectBuiltinIndex builtinIndex ) const;
        /** @brief 값 · 원소 주소 @p pValue 를 범위와 견줄 성분으로 읽습니다. 읽은 성분 수이고, 읽지 못하는 형식이거나 @p pValue 가 nullptr 이면 0 입니다. */
        [[nodiscard]] uint8 readRangeComponents( ReflectBuiltinIndex builtinIndex, const void* pValue, float64 ( &outArrComponent )[kMaxRangeComponentCount] ) const;
        /**
         * @brief Min · Max 를 적은 칸이면 범위 검사가 그 값을 읽을 수 있는지입니다. 적지 않은 칸은 true 입니다.
         * @details 읽는 칸은 비트필드 · 접근자가 아닌 칸의 값이나 중첩이 아닌 시퀀스의 원소이고, 형식은 `getRangeComponentCount` 가 0 이 아닌 것이다(`PropertyConstraints` 와 같은 갈래).
         *          별칭 형식 이름은 @p registry 로 푼다. 등록(`TypeRegistry::registerClass`)이 자기 표로 물어 false 인 칸에서 멈춘다.
         */
        [[nodiscard]] bool isDeclaredRangeReadable( const TypeRegistry& registry ) const;
        /**
         * @brief `MaxCount` 가 세는 길이를 값 주소 @p pValue 에서 읽습니다. 컨테이너는 원소 수, string 은 바이트 수, DynamicBitset 은 비트 수입니다.
         * @details 레이아웃 스키마가 쓰고 읽는 길이(`LayoutFieldCodec::writeCount`)와 같은 수다. 비트필드 · 접근자 칸이나 그 밖의 형식이면 false 입니다.
         *          @p builtinIndex 는 이 칸의 내장 형식 자리다(`resolveValueTypes` 의 `_builtinIndex`). 값마다 형식 이름으로 표를 다시 찾지 않는다(`readNumber` 와 같은 꼴).
         */
        [[nodiscard]] bool readMaxCountLength( ReflectBuiltinIndex builtinIndex, const void* pValue, size_t& outLength ) const;
        /** @brief `MaxCount` 를 적은 칸이면 그 길이를 셀 수 있는지입니다. 적지 않은 칸은 true 입니다. 등록(`TypeRegistry::registerClass`)이 false 인 칸에서 멈춘다. */
        [[nodiscard]] bool isDeclaredMaxCountReadable( const TypeRegistry& registry ) const;

        /**
         * @brief 객체 안 오프셋입니다. 비트필드는 그 비트가 든 바이트 번호입니다. 레이아웃 확인 · 덤프에만 씁니다.
         * @details 값 주소는 `getRawPointer` 로 얻는다. 오프셋을 직접 더하면 접근자(`_pValueAccessor`)를 건너뛰고, 비트필드는 같은 바이트의 다른 플래그를 덮는다.
         */
        [[nodiscard]] size_t getOffset() const noexcept { return _offset; }
        /** @brief 비트필드의 그 비트 마스크입니다. 비트필드가 아니면 `0xFF` 입니다(레이아웃 확인 · 덤프용). */
        [[nodiscard]] uint8 getBitMask() const noexcept { return _bitMask; }

        /**
         * @brief 비트필드의 그 비트만 씁니다(직렬화 · 값 복사용).
         * @return 비트필드가 아니면 아무것도 쓰지 않고 false 입니다.
         */
        [[nodiscard]] bool writeBitFieldSilently( void* pInstance, const bool bValue ) const noexcept
        {
            if ( _bIsBitField == SW_FALSE || pInstance == nullptr )
                return false;
            uint8& byte = *( static_cast<uint8*>( pInstance ) + _offset );
            byte        = bValue ? static_cast<uint8>( byte | _bitMask ) : static_cast<uint8>( byte & ~_bitMask );
            return true;
        }

    private:
        /**
         * @brief 비트필드의 바이트와 마스크를 이 빌드 구성의 실제 레이아웃에서 찾아 이 프로퍼티를 비트필드로 만듭니다.
         * @details 0 으로 채운 메모리에서 그 비트만 세우는 함수를 부르고, 바뀐 바이트와 비트를 읽는다. 언리얼의 `FBoolProperty` 가 UHT 가 만든 SetBit 함수로 하는 것과 같은 방식이다.
         *          파서가 libclang 으로 측정한 바이트는 쓰면 안 된다. 파서는 Debug 정의(`SW_DEBUG`, `_DEBUG`)를 모른 채 크기를 재기 때문이다.
         *          Debug 에서 커지는 멤버(`sw::string` 의 경쟁 검사 필드나 반복자 디버그) 뒤에 비트필드가 있으면 엉뚱한 바이트를 가리키고,
         *          씬을 읽을 때마다 그 위치의 다른 필드를 덮어쓴다. 비트필드가 아닌 프로퍼티는 `offsetof` 를 쓴다.
         * @param ownerSize 이 프로퍼티를 가진 타입의 크기(`sizeof`)
         * @param pSetBit   그 비트만 세우는 함수
         * @return 바이트 하나의 비트 하나를 찾았으면 true 입니다. 못 찾으면 오류를 남기고 마스크를 0 으로 둡니다. 서술자로 만드는 생성자는 그때 멈춥니다(조용히 빠지는 칸을 남기지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool resolveBitField( size_t ownerSize, PropertySetBitFunction pSetBit );

    private:
        /**
         * @brief 오프셋과 비트 마스크는 이 형식 안에서만 씁니다(`getRawPointer` · `getValue` · `setValue` · `writeBitFieldSilently`).
         * @details 밖에서 `인스턴스 + _offset` 을 만들면 비트필드는 그 바이트 주소가 되어 같은 바이트의 다른 플래그를 덮고, 접근자 프로퍼티는 엉뚱한 곳을 가리킨다.
         */
        uint8  _bitMask;
        size_t _offset;
    };
} // namespace sw
