/**
 * @file WesternCarcass.h
 * @brief 사냥을 다룹니다. 가죽 등급(1~3성은 원래 품질, 사용 무기, 명중 부위, 더 쏜 발 수로 정함), 가죽 손상, 사체 부패, 손질 전리품, 상인 매입 값을 계산합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;
    class GameplayContext;
    class ItemCatalog;
    class ItemStackList;
    class LootCatalog;
    class WesternCatalog;

    struct WesternPelt;

    /** @brief 땅(또는 말 등)에 있는 사체 하나입니다. */
    REFLECT()
    struct SW_KIT_API WesternCarcass
    {
        REFLECT_BODY();
        /** @brief 사냥한 한 마리의 사정입니다. */
        struct Kill
        {
            hashed_string _animalID{};
            hashed_string _weaponID{};    ///< 마지막(죽인) 무기
            hashed_string _zoneID{};      ///< 죽인 한 발이 맞은 부위
            int32         _hitCount{ 1 }; ///< 맞힌 발 수(첫 발 뒤로는 한 발마다 가죽이 상한다)
        };

        PROPERTY()
        hashed_string _animalID{};
        PROPERTY()
        float32 _ageHours{ 0.0f };
        PROPERTY()
        int32 _stars{ 0 }; ///< 잡았을 때의 등급(0이면 못 쓰는 가죽)
        uint8 _bSkinned{ SW_FALSE };

        /** @brief 잡은 사체를 만듭니다. */
        static WesternCarcass makeCarcass( const WesternCatalog& catalog, const ItemCatalog& items, const Kill& kill );
        /** @brief 사체를 @p gameHours 만큼 묵힙니다. */
        static void ageCarcass( WesternCarcass& inoutCarcass, float32 gameHours );
        static bool isRotten( const WesternCatalog& catalog, const WesternCarcass& carcass );
        /**
         * @brief 가죽을 벗깁니다(지금 등급 그대로). 이미 벗겼거나 썩었으면 false 를 반환합니다. 동물이 전리품 테이블을 적었으면 @p pLoot 로 굴려서 @p outItems 에 더하고, 적었는데 @p pLoot 가 없으면 오류를 남기고 false 이며 사체는 그대로입니다.
         *          전리품 줄의 조건은 @p pContext 로 봅니다(`LootCatalog::roll`).
         */
        [[nodiscard]] static bool skin( const WesternCatalog& catalog, WesternCarcass& inoutCarcass, const LootCatalog* pLoot, const GameplayContext* pContext, DeterministicRandom32& random,
                                        WesternPelt& outPelt, ItemStackList& outItems );
        /** @brief 상인이 가죽에 주는 값을 반환합니다(가죽 값 × 등급 배율, 센트 단위로 달러의 소수점을 정수로 바꾼 값). */
        static int32 computePeltPrice( const WesternCatalog& catalog, const WesternPelt& pelt );
        /** @brief 정육점이 사체 통째에 주는 값을 반환합니다(센트 단위이며, 가죽을 벗긴 사체는 절반이고 썩었으면 0). */
        static int32 computeCarcassPrice( const WesternCatalog& catalog, const WesternCarcass& carcass );

    private:
        // 상태가 없는 계산입니다. 등급 = 원래 품질 − (크기에 맞지 않는 무기면 1) − 부위 벌점 − (더 맞힌 발 × 벌점)이며, 0..품질 범위로 자릅니다.
        /**
         * @brief 잡은 순간의 가죽 등급(0..3)을 반환합니다. 모르는 동물이면 0 을 반환하고, 모르는 부위와 `WesternHuntWeapon` 조각이 없는 무기는 벌점이 없는 것으로 봅니다.
         * @param items 무기 조각(`WesternHuntWeaponFragment`)을 찾는 공통 아이템 카탈로그
         */
        FUNCTION( TestCallable )
        static int32 computePeltStars( const WesternCatalog& catalog, const ItemCatalog& items, const Kill& kill );
        /** @brief 썩은 정도를 반영한 사체의 지금 등급을 반환합니다. */
        FUNCTION( TestCallable )
        static int32 computeCarcassStars( const WesternCatalog& catalog, const WesternCarcass& carcass );
    };

    /** @brief 벗긴 가죽 하나입니다(썩지 않습니다). */
    REFLECT()
    struct WesternPelt
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _animalID{};
        PROPERTY()
        int32 _stars{ 0 };
    };
} // namespace sw
