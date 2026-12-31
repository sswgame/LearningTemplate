/**
 * @file PrefabViewPoolSet.h
 * @brief 프리팹마다 `PrefabViewPool` 하나를 두는 묶음입니다 — 종마다 모습이 다른 목록(몬스터 종의 프리팹)을 한 번의 `begin` → `show` … → `end` 로 보입니다.
 * @details `PrefabViewPool` 는 N 번째로 적은 것이 N 번째 인스턴스라 프리팹이 섞이면 앞 프레임의 다른 프리팹 인스턴스를 재쓴다. 그래서 프리팹(경로)마다 묶음을 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Client/View/PrefabViewPool.h"

namespace sw
{
    class GameModeViewComponent;
    class GameObjectManager;
    class PrefabAsset;
    struct AbsolutePosition;

    /** @class PrefabViewPoolSet @brief 프리팹마다의 `PrefabViewPool` 입니다. 게임 스레드(틱 뒤)에서만 씁니다. */
    class SW_GAME_API PrefabViewPoolSet
    {
    public:
        PrefabViewPoolSet() = default;
        /** @brief 뷰 @p view 의 묶음으로 만듭니다(`PrefabViewPool` 의 같은 생성자 — 베이스가 지우고 비우고 끈다). 안의 프리팹별 묶음은 등록하지 않는다. */
        explicit PrefabViewPoolSet( GameModeViewComponent& view );

        /** @brief 이번 프레임에 보일 것을 처음부터 적습니다(모든 묶음). */
        void begin();
        /** @brief 하나를 @p prefab 의 묶음에 적습니다(`PrefabViewPool::show`). 그 프리팹의 묶음이 아직 없으면 만듭니다. */
        [[nodiscard]] bool show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint );
        /** @brief 적지 않은 나머지 인스턴스를 끕니다(모든 묶음). */
        void end( GameObjectManager& manager );
        /** @brief 세운 인스턴스를 모두 지웁니다(플레이 끝). */
        void destroyAll( GameObjectManager& manager );

    private:
        unordered_map<hashed_string, PrefabViewPool> _mapBatch;
        GameModeViewComponent*                       _pBudgetView{ nullptr }; ///< 안의 묶음이 스폰 시간을 나눠 쓰는 뷰
    };
} // namespace sw
