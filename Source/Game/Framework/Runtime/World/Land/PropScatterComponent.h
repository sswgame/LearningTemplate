/**
 * @file PropScatterComponent.h
 * @brief 장식(나무, 꽃, 바위)을 흩뿌리는 컴포넌트를 정의합니다.
 * @details 시드가 고정된 배치를 영역 가장자리나 안쪽 격자로 둔다. 지형 위 규칙 배치(밀도, 경사, 높이, 레이어 필터)는 식생(`FoliageComponent`)의 몫이다.
 *          Placement 채널 마스크 볼륨(`MaskVolumeComponent`) 안은 비운다(식생과 같은 볼륨을 읽는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 흩뿌릴 위치의 형태입니다. */
    ENUM()
    enum class PropScatterMode : uint8
    {
        Edge = 0, ///< 영역 네 변을 따라 한 줄(잔디 가장자리의 나무)
        Fill,     ///< 영역 안쪽 격자(숲 · 꽃밭)
    };

    /** @brief 흩뿌리기 설정입니다. 컴포넌트가 칸 하나로 들고 계산 입력(`PropScatterParams`)이 그대로 싣는다 — 기본값은 이 선언 한 곳이다. */
    REFLECT()
    struct SW_GAME_API PropScatterSettings
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Region Min", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _regionMin{ -10.0f, 0.0f, -10.0f };
        PROPERTY( DisplayName = "Region Max", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _regionMax{ 10.0f, 0.0f, 10.0f };
        PROPERTY( DisplayName = "Spacing", Tooltip = "Distance between rows or grid cells", Min = 0.5, Units = m )
        float32 _spacing{ 5.0f };
        PROPERTY( DisplayName = "Along Jitter", Tooltip = "Random offset along an edge row", Min = 0.0, Units = m )
        float32 _alongJitter{ 1.0f };
        PROPERTY( DisplayName = "Inward Jitter", Tooltip = "Random offset inwards from an edge (both axes in Fill mode)", Min = 0.0, Units = m )
        float32 _inwardJitter{ 1.0f };
        PROPERTY( DisplayName = "Scale Min", Min = 0.01 )
        float32 _scaleMin{ 1.0f };
        PROPERTY( DisplayName = "Scale Max", Min = 0.01 )
        float32 _scaleMax{ 1.0f };
        PROPERTY( DisplayName = "Seed", Tooltip = "Same seed, same layout" )
        uint32 _seed{ RandomMix::kGoldenRatio32 };
        PROPERTY( DisplayName = "Mode", Tooltip = "Edge rows or a filled grid" )
        PropScatterMode _mode{ PropScatterMode::Edge };
    };

    /** @brief 흩뿌리기의 입력입니다. 컴포넌트의 설정 · 모델에 마스크 모양을 더한 것이며, 계산은 씬 없이 테스트할 수 있습니다. */
    struct PropScatterParams
    {
        vector<FoliageMesh>       _listModel{};
        vector<PlacedVolumeShape> _listMaskShape{}; ///< 아무것도 놓지 않는 모양(Placement 채널 마스크 볼륨을 영역과 같은 좌표로 옮긴 것)
        PropScatterSettings       _settings{};      ///< 영역은 놓을 좌표계(프레임 로컬이나 지금 월드 원점 기준)다
    };

    /** @brief 놓을 것 하나입니다. */
    struct SW_GAME_API PropScatterPlacement
    {
        float3  _position{};
        float32 _scale{ 1.0f };
        float32 _yaw{ 0.0f }; ///< 라디안
        int32   _modelIndex{ 0 };

        /**
         * @brief 놓을 자리 수의 상한입니다. 넘는 영역 · 간격이면 오류를 남기고 아무것도 놓지 않습니다.
         * @details 상한이 없으면 큰 영역에 작은 간격(또는 무한대 끝)이 int32 칸 번호를 넘겨(정의되지 않은 동작) 끝나지 않거나 수십억 오브젝트를 만들었다. 숲 한 덩이는 수천이다.
         */
        static constexpr int32 kMaxPlacementCount = 100000;

        // 배치 계산입니다. 같은 입력이면 같은 배치가 나옵니다.
        // 난수는 `DeterministicRandom32`(xorshift32)이고 모델은 그 가중치 고르기로 고른다. 시드 0 은 거절한다(단언 오류).
        /** @brief 배치를 계산합니다. 높이는 영역의 최소 y 입니다. */
        static void computePlacements( const PropScatterParams& params, vector<PropScatterPlacement>& outListPlacement );
        /**
         * @brief 모델 목록이 그릴 수 있는 모양인지 봅니다. 문제가 있으면 첫 문제가 오류입니다.
         * @details 메시가 비면 안 된다. 구간을 적은 모델은 구간마다 이름 · 머티리얼이 있어야 하고 이름이 겹치면 안 되며, 컴포넌트 머티리얼(@p componentMaterial)과
         *          함께 적으면 안 된다(어느 쪽이 그릴지 모호하다). 구간 없는 모델은 컴포넌트 머티리얼로 그린다(비면 장면 기본).
         */
        [[nodiscard]] static expected<void> validateModels( const vector<FoliageMesh>& listModel, string_view componentMaterial );
    };

    /**
     * @class PropScatterComponent
     * @brief 플레이가 시작되면 배치대로 메시 오브젝트를 스폰하고, 끝나면 정리합니다.
     * @details 씬에는 설정만 저장된다. 스폰한 오브젝트는 저장하지 않는 런타임 산출물이다.
     *          영역 · 제외 원은 이 오브젝트의 씬 컴포넌트 기준이고(스폰한 것도 거기 붙는다), 씬 컴포넌트가 없으면 월드 좌표다.
     *          스폰한 오브젝트는 핸들로 보관한다. 시작이 자리를 계산하고 `continueBeginPlay` 가 하나씩 세워, 백 개 넘는 숲이 한 프레임을 막지 않는다. 틱하지는 않는다.
     *          핸들 목록은 PROPERTY 이다. 핫 리로드는 오브젝트를 같은 id 로 복원하므로, 다시 만든 컴포넌트가 그 핸들로 스폰한 오브젝트를 알아보고 한 벌 더 스폰하지 않는다.
     *          에디터는 플레이 전 상태로 되돌리므로 씬 파일에는 빈 목록이 남는다.
     */
    REFLECT( Category = "World", DisplayName = "Prop Scatter", Tooltip = "Scatters seeded decoration meshes along or inside a region at play start" )
    class SW_GAME_API PropScatterComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PropScatterComponent( GameObject& owner );
        ~PropScatterComponent() override = default;

        /** @brief 놓을 자리를 계산해 둡니다. 세우는 것은 `continueBeginPlay` 다. */
        void onBeginPlay() override;
        /** @brief 남은 소품 하나를 세웁니다. 다 세웠으면 true 입니다. */
        [[nodiscard]] bool continueBeginPlay() override;
        void               onEndPlay() override;
        /** @brief 아직 세우지 않은 월드 기준 자리를 새 원점으로 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 고를 모델 목록을 바꿉니다. 다음 시작부터 적용됩니다. */
        void setModels( const vector<FoliageMesh>& listModel ) { _listModel = listModel; }

    private:
        /** @brief 모델을 검사하고 지금 설정의 자리와 모델 목록을 대기 목록에 둡니다. 모델이 잘못됐으면 오류를 남기고 비운 채 둡니다. */
        void collectPendingPlacements();
        void clearPendingPlacements();
        void spawnProp( GameObjectManager& manager, const PropScatterPlacement& placement );
        /** @brief 스폰한 오브젝트를 모두 지웁니다. 다시 스폰하기 전과 플레이가 끝날 때 부릅니다. */
        void despawnProps();
        /** @brief 든 핸들이 하나 이상이고 모두 살아 있는 오브젝트로 풀리면 true 입니다. */
        bool isEverySpawnedPropAlive() const;
        /** @brief 지금 PROPERTY 값으로 계산 입력을 만듭니다. */
        FUNCTION( TestCallable )
        PropScatterParams makeParams() const;

    private:
        PROPERTY( Category = "Scatter", DisplayName = "Models", Tooltip = "Meshes to pick from, with weights" )
        vector<FoliageMesh> _listModel{};
        PROPERTY( Category = "Scatter", DisplayName = "Material", Tooltip = "Material of every prop; empty uses the scene default" )
        AssetRef<Material> _materialPath;
        PROPERTY( Required, Category = "Scatter", DisplayName = "Prop Name", Tooltip = "Name of the spawned objects" )
        string _propName{};
        PROPERTY( Category = "Scatter", DisplayName = "Settings", Tooltip = "Region, spacing, jitter, scale, seed and mode" )
        PropScatterSettings _settings{};

        PROPERTY( Category = "Scatter", DisplayName = "Spawned", Tooltip = "Props spawned at play start (runtime)" )
        vector<GameObjectHandle> _listSpawned{};
        PROPERTY( NoSave )
        vector<PropScatterPlacement> _listPendingPlacement; ///< 시작이 계산한 자리. 다 세우면 비운다
        PROPERTY( NoSave )
        vector<FoliageMesh> _listPendingModel; ///< 자리를 계산할 때의 모델 목록
        PROPERTY( NoSave )
        uint32 _nextPlacementIndex; ///< `_listPendingPlacement` 에서 다음에 세울 자리
    };
} // namespace sw
