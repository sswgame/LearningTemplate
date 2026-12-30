/**
 * @file SpawnedChildKey.h
 * @brief 파생 오브젝트의 안정 열쇠(`SpawnedChildKey`)와 장부 기록 · 몸 상태 형식입니다. 장부는 `SpawnedChildRegistry.h` 다(씬 헤더가 잠금 · 맵을 끌어오지 않게 나눴다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    struct ObjectIDRemap;

    /**
     * @brief 한 주인 컴포넌트 안에서 파생 하나를 가리키는 안정 열쇠입니다. 위 32 비트는 주인이 세우는 종류, 아래 32 비트는 그 종류 안의 안정 정체입니다.
     * @details 안정 정체는 주인 상태에 실린 값(칸 id · 단조 스폰 번호처럼 지워도 다시 쓰지 않는 값)이다. 세운 차례를 열쇠로 쓰면 상태 목록에서 지운 칸을
     *          맨 끝 원소로 메우는(swap-and-pop) 주인의 복원 차례가 살아 있는 것의 세운 차례와 어긋나 짝이 바뀐다. 날 정수로 받지 않는 까닭은 종류를 빠뜨린 열쇠가
     *          다른 종류의 열쇠와 겹쳐도 컴파일이 통과했기 때문이다.
     */
    class SpawnedChildKey final
    {
    public:
        constexpr SpawnedChildKey() = default;

        /** @brief 종류 @p type 의 안정 정체 @p stableID 입니다. 한 주인이 종류 하나만 세우면 종류는 0 이다. */
        [[nodiscard]] static constexpr SpawnedChildKey make( uint32 type, uint32 stableID ) { return SpawnedChildKey{ ( static_cast<uint64>( type ) << 32 ) | stableID }; }
        /** @brief 저장한 값(`getValue`)으로 되돌립니다. 스냅숏 · 몸 상태 읽기만 씁니다. */
        [[nodiscard]] static constexpr SpawnedChildKey fromSavedValue( uint64 value ) { return SpawnedChildKey{ value }; }

        [[nodiscard]] constexpr uint64 getValue() const { return _value; }

        constexpr bool operator==( const SpawnedChildKey& other ) const { return _value == other._value; }
        constexpr bool operator!=( const SpawnedChildKey& other ) const { return _value != other._value; }
        constexpr bool operator<( const SpawnedChildKey& other ) const { return _value < other._value; }

    private:
        explicit constexpr SpawnedChildKey( uint64 value )
            : _value{ value }
        {
        }

    private:
        uint64 _value{ 0 };
    };

    /** @brief 주인 컴포넌트가 세운 파생 오브젝트 하나의 기록입니다. */
    struct SpawnedChildRecord
    {
        GameObjectHandle _object{};  ///< 파생 오브젝트
        ComponentHandle  _spawner{}; ///< 세운 컴포넌트
        SpawnedChildKey  _key{};     ///< 주인 안의 열쇠(작을수록 앞)
    };

    /** @brief 파생 몸 하나의 상태입니다. 주인 안의 열쇠와 몸의 코덱 바이트(`ComponentStateCodec::captureObject`)입니다. */
    struct SpawnedChildState
    {
        SpawnedChildKey _key{};
        vector<uint8>   _bytes{};
        /** @brief 다른 실행에서 읽은 바이트의 오브젝트 id 를 옮길 표입니다(저장하지 않는다). 몸은 복원 뒤에 다시 서므로 상태와 함께 쥔다. */
        shared_ptr<const ObjectIDRemap> _pRemap{};
    };

} // namespace sw
