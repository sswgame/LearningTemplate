/**
 * @file Blackboard.h
 * @brief AI 의 메모장입니다. 이름으로 값(실수, 정수, 참거짓, 위치, 오브젝트 id)을 저장하고, 행동 트리의 조건과 작업이 읽고 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 값의 종류입니다. */
    ENUM()
    enum class BlackboardValueKind : uint8
    {
        None = 0,
        Float,
        Int,
        Bool,
        Vector,
        Object ///< 오브젝트나 유닛의 id. 핸들을 하나로 묶은 값이다(`SlotHandle::packed` 등)
    };

    /** @brief 값 하나입니다. 종류에 맞는 필드만 씁니다. */
    struct SW_GAME_API BlackboardValue
    {
        float3              _vector{};
        uint64              _object{ 0 };
        float32             _float{ 0.0f };
        int32               _int{ 0 };
        BlackboardValueKind _type{ BlackboardValueKind::None };

        /** @brief 비교에 쓰는 수치입니다. 참거짓과 오브젝트는 0 이 아니면 1 입니다. */
        float32 computeNumeric() const;
        /** @brief 값이 있으면 true 입니다. 오브젝트는 0(없음)이면, 참거짓은 false 면 없는 것으로 본다(언리얼 Is Set). */
        bool isSet() const;
        /** @brief 디버거가 보이는 글입니다(종류에 맞는 값 — `1.5` · `true` · `(1, 2, 3)` · `#id`). */
        string formatText() const;
        /** @brief 수로 읽고 쓰는 종류(실수 · 정수 · 참거짓)이면 true 입니다(`Blackboard::setNumberByName` · 트리의 수 키 검사). */
        static bool isNumberKind( BlackboardValueKind kind ) { return kind == BlackboardValueKind::Float || kind == BlackboardValueKind::Int || kind == BlackboardValueKind::Bool; }
    };

    /** @brief 데이터(장면 · 프리팹의 조종자 칸)가 선언하는 키 하나입니다. 언리얼 `UBlackboardData` 의 키 항목(`FBlackboardEntry`) 자리다. */
    REFLECT()
    struct SW_GAME_API BlackboardKeyDeclaration
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key name" )
        hashed_string _name{};
        PROPERTY( Required, Tooltip = "Kind of value the key holds" )
        BlackboardValueKind _kind{ BlackboardValueKind::None };
    };
} // namespace sw

namespace sw
{
    struct WorldOrigin;

    class Blackboard;

    /** @brief 조건(`blackboard` · `hasBlackboard`)이 읽는 칸입니다. */
    struct BlackboardSlot
    {
        using Type                      = const Blackboard;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "BBRD" );
    };

    /** @brief 동작이 쓰는 칸입니다. */
    struct BlackboardWriteSlot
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
        static constexpr BlackboardValueKind kKind = BlackboardValueKind::Float;
    };
    template <>
    struct BlackboardValueTraits<int32>
    {
        static constexpr BlackboardValueKind kKind = BlackboardValueKind::Int;
    };
    template <>
    struct BlackboardValueTraits<bool>
    {
        static constexpr BlackboardValueKind kKind = BlackboardValueKind::Bool;
    };
    template <>
    struct BlackboardValueTraits<float3>
    {
        static constexpr BlackboardValueKind kKind = BlackboardValueKind::Vector;
    };
    template <>
    struct BlackboardValueTraits<uint64>
    {
        static constexpr BlackboardValueKind kKind = BlackboardValueKind::Object;
    };

    using BlackboardKeyHash = decltype( hashed_string::computeHash( {} ) ); ///< 이름 해시 형식(`hashed_string::hash_type` 은 비공개라 반환 형식으로 받는다)

    /**
     * @brief 형식이 붙은 블랙보드 키입니다. 쓰는 쪽이 `static constexpr BlackboardKey<float32> kHealth{ "Health" };` 로 한 번 선언하고 그 상수로만 읽고 쓴다.
     * @details 언리얼 `FBlackboardKeySelector` 자리다. 실수로 둔 키를 위치로 읽는 호출은 컴파일되지 않는다.
     *          해시를 컴파일 때 구해 두므로 찾을 때 이름을 intern 하지 않는다(`hashed_string::computeHash` 와 `getHash` 는 같은 값).
     */
    template <typename T>
    struct BlackboardKey
    {
        using ValueType                            = T;
        static constexpr BlackboardValueKind kKind = BlackboardValueTraits<T>::kKind;

        const utf8*       _pName;
        BlackboardKeyHash _hash;

        template <size_t N>
        constexpr BlackboardKey( const utf8 ( &name )[N] )
            : _pName{ name }
            , _hash{ hashed_string::computeHash( std::basic_string_view<utf8>{ name, N - 1 } ) }
        {
        }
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
    class SW_GAME_API Blackboard
    {
    public:
        Blackboard();

        /** @brief 키를 선언합니다. 같은 이름을 같은 종류로 다시 선언하면 그대로이고, 다른 종류면 어설트입니다. */
        template <typename... TKeys>
        void declare( const TKeys&... keys )
        {
            ( declareKey( hashed_string{ keys._pName }, keys._hash, TKeys::kKind ), ... );
        }
        /**
         * @brief 데이터가 정한 키(`BlackboardKeyDeclaration`)를 선언합니다. 같은 이름이 코드에서 다른 종류로 선언됐으면 `declare` 와 같이 오류 로그와 어설트입니다.
         * @details 이름이 비었거나 종류가 `None` 이면 오류를 남기고 선언하지 않는다(값 칸이 없는 키다).
         */
        void declareByName( const hashed_string& name, BlackboardValueKind kind );

        template <typename T>
        void set( const BlackboardKey<T>& key, const typename BlackboardKey<T>::ValueType& value )
        {
            BlackboardValue* pValue = acquireValue( key._hash, key._pName );
            if ( pValue != nullptr )
                storeValue( *pValue, value );
        }
        /** @brief 값을 읽습니다. 두지 않았거나 지운 값이면 비어 있습니다. */
        template <typename T>
        [[nodiscard]] optional<T> get( const BlackboardKey<T>& key ) const
        {
            const BlackboardValue* pValue = findDeclared( key._hash, key._pName );
            if ( pValue == nullptr || pValue->_type == BlackboardValueKind::None )
                return nullopt;
            return loadValue( *pValue, static_cast<const T*>( nullptr ) );
        }
        /** @brief 값이 있으면 true 입니다. 오브젝트는 0(없음)이면, 참거짓은 false 면 없는 것으로 본다(언리얼 Is Set). */
        template <typename T>
        bool isSet( const BlackboardKey<T>& key ) const
        {
            const BlackboardValue* pValue = findDeclared( key._hash, key._pName );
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
        const BlackboardValue* findValue( const hashed_string& name ) const;
        /** @brief 선언한 키 @p name 의 종류입니다. 선언에 없으면 `None` 입니다. */
        BlackboardValueKind getDeclaredKind( const hashed_string& name ) const;
        /** @brief 위치 키 @p name 의 값입니다. 선언에 없거나 위치 키가 아니면 오류를 남기고 비어 있습니다. 두지 않았어도 비어 있습니다. */
        [[nodiscard]] optional<float3> findPositionByName( const hashed_string& name ) const;
        /** @brief 수치 키(실수 · 정수 · 참거짓) @p name 에 @p value 를 그 키의 종류로 둡니다. 선언에 없거나 수치 키가 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool setNumberByName( const hashed_string& name, float32 value );
        /** @brief @p from 의 값을 @p to 에 복사합니다. 종류가 다르면 오류이고, @p from 이 비었으면 false 이며 @p to 는 그대로입니다. */
        [[nodiscard]] bool copyByName( const hashed_string& from, const hashed_string& to );
        /** @brief 키 @p name 의 값을 지웁니다. 선언에 없으면 오류를 남기고 false 입니다. */
        bool clearByName( const hashed_string& name );

        uint32 getRevision() const { return _revision; }
        /** @brief 둔 값의 키 이름을 이름순으로 @p outListKey 에 채웁니다(먼저 비운다). 디버거가 읽는다. */
        void collectKeys( vector<hashed_string>& outListKey ) const;

    private:
        /** @brief 선언 하나입니다. 값의 종류(`_value._type`)는 두지 않았으면 `None`, 두면 `_kind` 다. */
        struct Entry
        {
            hashed_string       _name{};
            BlackboardKeyHash   _hash{ 0 };
            BlackboardValueKind _kind{ BlackboardValueKind::None };
            BlackboardValue     _value{};
        };

        void             declareKey( const hashed_string& name, BlackboardKeyHash hash, BlackboardValueKind kind );
        optional<uint32> findIndex( BlackboardKeyHash hash ) const;
        optional<uint32> findIndexByName( const hashed_string& name ) const;
        /** @brief 코드 키의 칸 번호입니다. 선언하지 않은 키면 오류 로그와 어설트이고 비어 있습니다(선언을 빠뜨린 코드다). */
        optional<uint32>       requireIndex( BlackboardKeyHash hash, const utf8* pName ) const;
        const BlackboardValue* findDeclared( BlackboardKeyHash hash, const utf8* pName ) const;
        BlackboardValue*       acquireValue( BlackboardKeyHash hash, const utf8* pName );
        void                   clearAt( const optional<uint32>& index );

        static void    storeValue( BlackboardValue& value, float32 number ) { value._float = number; }
        static void    storeValue( BlackboardValue& value, int32 number ) { value._int = number; }
        static void    storeValue( BlackboardValue& value, bool bValue ) { value._int = bValue ? 1 : 0; }
        static void    storeValue( BlackboardValue& value, const float3& position ) { value._vector = position; }
        static void    storeValue( BlackboardValue& value, uint64 objectID ) { value._object = objectID; }
        static float32 loadValue( const BlackboardValue& value, const float32* ) { return value._float; }
        static int32   loadValue( const BlackboardValue& value, const int32* ) { return value._int; }
        static bool    loadValue( const BlackboardValue& value, const bool* ) { return value._int != 0; }
        static float3  loadValue( const BlackboardValue& value, const float3* ) { return value._vector; }
        static uint64  loadValue( const BlackboardValue& value, const uint64* ) { return value._object; }

    private:
        vector<Entry> _listEntry; ///< 선언 차례. 키가 수십 개 이하라 해시 비교로 훑는 쪽이 해시 표보다 싸고, 값을 두고 지울 때 할당이 없다
        uint32        _revision;
    };
} // namespace sw
