/**
 * @file Blackboard.h
 * @brief AI 의 메모장입니다. 이름으로 값(실수, 정수, 참거짓, 위치, 오브젝트 id)을 저장하고, 행동 트리의 조건과 작업이 읽고 씁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 값의 종류입니다. */
    ENUM()
    enum class BlackboardValueType : uint8
    {
        None = 0,
        Float,
        Int,
        Bool,
        Vector,
        Object, ///< 오브젝트나 유닛의 id. 핸들을 하나로 묶은 값이다(`SlotHandle::getPacked` 등)
        Count,
    };

    /** @brief 데이터(장면 · 프리팹의 조종자 칸)가 선언하는 키 하나입니다. 언리얼 `UBlackboardData` 의 키 항목(`FBlackboardEntry`) 자리다. */
    REFLECT()
    struct SW_GAME_API BlackboardKeyDeclaration
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key name" )
        hashed_string _name{};
        PROPERTY( Required, Tooltip = "Type of value the key holds" )
        BlackboardValueType _type{ BlackboardValueType::None };
    };

    struct WorldOrigin;

    class Blackboard;
    class GameObject;

    /** @brief 조건(`blackboard` · `hasBlackboard`)이 읽는 칸입니다. */
    struct BlackboardContextKey
    {
        using Type                      = const Blackboard;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "BBRD" );
    };

    /** @brief 동작이 쓰는 칸입니다. */
    struct BlackboardWriteContextKey
    {
        using Type                      = Blackboard;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "BBWR" );
    };

    /** @brief 키 형식 @p T 가 담는 값의 종류입니다. 아래 다섯 형식만 키가 된다(그 밖의 형식은 정의가 없어 컴파일 오류). */
    template <typename T>
    struct BlackboardValueTraits;
    template <>
    struct BlackboardValueTraits<float32>
    {
        static constexpr BlackboardValueType kType = BlackboardValueType::Float;
    };
    template <>
    struct BlackboardValueTraits<int32>
    {
        static constexpr BlackboardValueType kType = BlackboardValueType::Int;
    };
    template <>
    struct BlackboardValueTraits<bool>
    {
        static constexpr BlackboardValueType kType = BlackboardValueType::Bool;
    };
    template <>
    struct BlackboardValueTraits<float3>
    {
        static constexpr BlackboardValueType kType = BlackboardValueType::Vector;
    };
    template <>
    struct BlackboardValueTraits<uint64>
    {
        static constexpr BlackboardValueType kType = BlackboardValueType::Object;
    };

    /**
     * @brief 형식이 붙은 블랙보드 키입니다. 쓰는 쪽이 `static constexpr BlackboardKey<float32> kHealth{ "Health" };` 로 한 번 선언하고 그 상수로만 읽고 쓴다.
     * @details 언리얼 `FBlackboardKeySelector` 자리다. 실수로 둔 키를 위치로 읽는 호출은 컴파일되지 않는다. 이름 · 해시는 `HashedNameLiteral` 이 든다.
     */
    template <typename T>
    struct BlackboardKey : HashedNameLiteral
    {
        using ValueType                            = T;
        static constexpr BlackboardValueType kType = BlackboardValueTraits<T>::kType;

        using HashedNameLiteral::HashedNameLiteral;
    };

    /**
     * @class Blackboard
     * @brief 언리얼 `UBlackboardComponent` 의 자리입니다. 값이 바뀔 때마다 리비전이 올라 행동 트리가 "바뀌었으면 다시 본다" 를 싸게 합니다.
     * @details 키는 주인(조종자)이 생성자에서 `declare` 로 선언하고, 데이터가 정한 키는 로드 뒤 `declareByName` 으로 더한다(언리얼 `UBlackboardData` 의 키 목록).
     *          선언한 키만 값 칸이 있고, 칸은 선언 차례의 평평한 배열이다.
     *          코드는 형식 키(`BlackboardKey<T>`)로만 읽고 쓴다. 데이터(행동 트리)가 이름으로 부르는 키는 트리를 붙일 때
     *          `BehaviorTree::validateBlackboard` 가 선언과 대조해, 없는 키와 종류가 다른 키를 로드 오류로 낸다.
     *          선언했지만 아직 두지 않은(또는 지운) 값은 읽으면 비어 있다(언리얼 `GetValueAsFloat` 처럼 0 을 돌려주지 않는다, 데이터 주도 계획 7.3).
     */
    REFLECT( DevReflect )
    class SW_GAME_API Blackboard
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 값 하나입니다. 종류에 맞는 필드만 씁니다. */
        REFLECT( DevReflect )
        struct SW_GAME_API Value
        {
            REFLECT_BODY( DevReflect );
            uint64              _object{ 0 };
            float3              _vector{};
            float32             _float{ 0.0f };
            int32               _int{ 0 };
            BlackboardValueType _type{ BlackboardValueType::None };

            /** @brief 비교에 쓰는 수치입니다. 참거짓과 오브젝트는 0 이 아니면 1 입니다. */
            float32 computeNumeric() const;
            /** @brief 값이 있으면 true 입니다. 오브젝트는 0(없음)이면, 참거짓은 false 면 없는 것으로 본다(언리얼 Is Set). */
            bool isSet() const;
            /** @brief 디버거가 보이는 글입니다(종류에 맞는 값 — `1.5` · `true` · `(1, 2, 3)` · `#id`). */
            fixed_string<constant::buffer::kMax128> formatText() const;
            /** @brief 수로 읽고 쓰는 종류(실수 · 정수 · 참거짓)이면 true 입니다(`Blackboard::setNumberByName` · 트리의 수 키 검사). */
            static bool isNumberType( BlackboardValueType type );
        };

        Blackboard();
        /** @brief 오브젝트 @p owner 의 블랙보드입니다. 변경 이력이 누구의 값인지 그 이름으로 적습니다. @p owner 는 이 블랙보드보다 오래 살아야 합니다. */
        explicit Blackboard( const GameObject& owner );

        /** @brief 키를 선언합니다. 같은 이름을 같은 종류로 다시 선언하면 그대로이고, 다른 종류면 어설트입니다. */
        template <typename... TKeys>
        void declare( const TKeys&... keys )
        {
            ( declareKey( hashed_string{ keys._pName }, keys._hash, TKeys::kType ), ... );
        }
        /**
         * @brief 데이터가 정한 키(`BlackboardKeyDeclaration`)를 선언합니다. 같은 이름이 코드에서 다른 종류로 선언됐으면 `declare` 와 같이 오류 로그와 어설트입니다.
         * @details 이름이 비었거나 종류가 `None` 이면 오류를 남기고 선언하지 않는다(값 칸이 없는 키다).
         */
        void declareByName( const hashed_string& name, BlackboardValueType type );

        template <typename T>
        void set( const BlackboardKey<T>& key, const typename BlackboardKey<T>::ValueType& value )
        {
            Value written{};
            storeValue( written, value );
            writeDeclared( key._hash, key._pName, written );
        }
        /** @brief 값을 읽습니다. 두지 않았거나 지운 값이면 비어 있습니다. */
        template <typename T>
        [[nodiscard]] optional<T> get( const BlackboardKey<T>& key ) const
        {
            const Value* pValue = findDeclared( key._hash, key._pName );
            if ( pValue == nullptr || pValue->_type == BlackboardValueType::None )
                return nullopt;
            return loadValue( *pValue, static_cast<const T*>( nullptr ) );
        }
        /** @brief 값이 있으면 true 입니다. 오브젝트는 0(없음)이면, 참거짓은 false 면 없는 것으로 본다(언리얼 Is Set). */
        template <typename T>
        bool isSet( const BlackboardKey<T>& key ) const
        {
            const Value* pValue = findDeclared( key._hash, key._pName );
            return pValue != nullptr && pValue->isSet();
        }
        /** @brief 값을 지웁니다. 지운 뒤에는 `isSet` 이 false 입니다. */
        template <typename T>
        void clearValue( const BlackboardKey<T>& key )
        {
            clearAt( requireIndex( key._hash, key._pName ) );
        }
        /** @brief 값을 모두 지웁니다. 선언은 남습니다. */
        void clear();
        /** @brief 월드 원점이 옮겨졌습니다. 벡터 값(모두 위치다)을 @p delta 만큼 옮깁니다. 기준만 바뀌었으므로 리비전은 오르지 않습니다. */
        void shiftWorldOrigin( const float3& delta );
        /**
         * @brief 둔 값들을 쓰거나 읽습니다(읽기는 통째로 바꾼다). 벡터는 위치라 @p origin 으로 절대 자리로 싣는다. 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있어서다.
         * @details 읽은 키가 선언에 없거나 종류가 다르면 거절한다.
         */
        void serializeState( StateIO& io, const WorldOrigin& origin );

        // 아래는 데이터가 이름으로 부르는 키다. 이름은 트리를 붙일 때 `BehaviorTree::validateBlackboard` 가 선언과 대조했다.
        /** @brief 선언한 키 @p name 의 값입니다. 선언에 없으면 nullptr, 두지 않았으면 종류가 `None` 입니다. 디버거 · 감시 값 · 데이터 조건이 읽는다. */
        const Value* findValue( const hashed_string& name ) const;
        /** @brief 선언한 키 @p name 의 종류입니다. 선언에 없으면 `None` 입니다. */
        BlackboardValueType getDeclaredType( const hashed_string& name ) const;
        /** @brief 위치 키 @p name 의 값입니다. 선언에 없거나 위치 키가 아니면 오류를 남기고 비어 있습니다. 두지 않았어도 비어 있습니다. */
        [[nodiscard]] optional<float3> findPositionByName( const hashed_string& name ) const;
        /** @brief 수치 키(실수 · 정수 · 참거짓) @p name 에 @p value 를 그 키의 종류로 둡니다. 선언에 없거나 수치 키가 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool setNumberByName( const hashed_string& name, float32 value );
        /** @brief @p from 의 값을 @p to 에 복사합니다. 종류가 다르면 오류이고, @p from 이 비었으면 false 이며 @p to 는 그대로입니다. */
        [[nodiscard]] bool copyByName( const hashed_string& from, const hashed_string& to );
        /** @brief 키 @p name 의 값을 지웁니다. 선언에 없으면 오류를 남기고 false 입니다. */
        bool clearByName( const hashed_string& name );

        /** @brief 둔 값의 키 이름을 이름순으로 @p outListKey 에 채웁니다(먼저 비운다). 디버거가 읽는다. */
        void collectKeys( vector<hashed_string>& outListKey ) const;

    private:
        /** @brief 선언 하나입니다. 값의 종류(`_value._type`)는 두지 않았으면 `None`, 두면 `_type` 다. */
        REFLECT( DevReflect )
        struct Entry
        {
            REFLECT_BODY( DevReflect );
            hashed_string       _name{};
            NameHash            _hash{ 0 };
            BlackboardValueType _type{ BlackboardValueType::None };
            Value               _value{};
        };

        void             declareKey( const hashed_string& name, NameHash hash, BlackboardValueType type );
        optional<uint32> findIndex( NameHash hash ) const;
        optional<uint32> findIndexByName( const hashed_string& name ) const;
        /** @brief 코드 키의 칸 번호입니다. 선언하지 않은 키면 오류 로그와 어설트이고 비어 있습니다(선언을 빠뜨린 코드다). */
        optional<uint32> requireIndex( NameHash hash, const utf8* pName ) const;
        const Value*     findDeclared( NameHash hash, const utf8* pName ) const;
        /** @brief 선언한 코드 키에 @p value 를 그 키의 종류로 둡니다. 선언하지 않은 키면 `requireIndex` 의 오류이고 그대로입니다. */
        void writeDeclared( NameHash hash, const utf8* pName, const Value& value );
        void clearAt( const optional<uint32> index );
        /**
         * @brief 실행 중의 값 쓰기는 모두 여기를 지납니다. 개발 도구의 변경 이력(`IStateChangeListener`)이 켜져 있으면 앞 값과 새 값을 알립니다.
         * @details 저장을 되돌리는 읽기(`serializeState`)와 원점 이동은 누가 값을 바꾼 것이 아니라 지나지 않는다.
         */
        void assignValue( Entry& entry, const Value& value );

        static void    storeValue( Value& value, float32 number ) { value._float = number; }
        static void    storeValue( Value& value, int32 number ) { value._int = number; }
        static void    storeValue( Value& value, bool bValue ) { value._int = bValue ? 1 : 0; }
        static void    storeValue( Value& value, const float3& position ) { value._vector = position; }
        static void    storeValue( Value& value, uint64 objectID ) { value._object = objectID; }
        static float32 loadValue( const Value& value, const float32* ) { return value._float; }
        static int32   loadValue( const Value& value, const int32* ) { return value._int; }
        static bool    loadValue( const Value& value, const bool* ) { return value._int != 0; }
        static float3  loadValue( const Value& value, const float3* ) { return value._vector; }
        static uint64  loadValue( const Value& value, const uint64* ) { return value._object; }

    private:
        vector<Entry>     _listEntry; ///< 선언 차례. 키가 수십 개 이하라 해시 비교로 훑는 쪽이 해시 표보다 싸고, 값을 두고 지울 때 할당이 없다
        const GameObject* _pOwner;    ///< 이름만 읽는다. 오브젝트가 아닌 주인(RTS 지휘관)이면 nullptr
    };
} // namespace sw
