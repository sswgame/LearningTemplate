/**
 * @file FarmCropComponent.h
 * @brief 밭 칸 하나의 작물 모습 — 디렉터 밭의 같은 칸을 따라 단계 모델 · 크기 · 색 · 보임을 맞춥니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Foundation/GameMode/GameFrameworkComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FarmCropComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 디렉터는 핸들로 들고 매 프레임 풉니다.
     * @details 단계(0..4) · 다 자람 · 시듦 · 작물이 바뀔 때만 다시 칠합니다. 모델은 Kenney Nature Kit — 옥수수는 제 단계 모델, 나머지는 잎 두 단계,
     *          다 자라면 제 모델(무 · 당근 · 호박 · 옥수수)이고, 제 모델이 없는 작물은 잎에 작물 색을 입힙니다. 모델은 밭 뷰가 미리 쥐고 있어 바꿀 때 읽지 않습니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Crop View", Tooltip = "Shows the crop of one field tile of the farm game mode" )
    class SW_KIT_CLIENT_API FarmCropComponent : public GameFrameworkComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 디렉터(PrePhysics)가 이 프레임의 행동을 끝낸 뒤에 읽는다.

        FarmCropComponent();
        ~FarmCropComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 따라갈 디렉터와 칸 번호(행 우선)를 정합니다(밭 뷰가 스폰한 뒤 부른다). */
        void assignTile( GameObjectHandle gameMode, int32 tileIndex );

        // 작물 → 모델은 밭 뷰의 작물 모델 표(씬 데이터, `FarmFieldViewComponent::findReadyModel` · `findGrowingModel`)가 정한다.

    private:
        PROPERTY( Category = "Tile", DisplayName = "Tile Index", Tooltip = "Row-major tile of the game mode field" )
        int32 _tileIndex{ constant::invalid_index::kInt32 };
        /**
         * @brief Kenney Nature Kit 모델은 키트 1 칸이 밭 1 칸이지만, 비스듬히 내려다보는 직교 카메라에서는 작물이 작아 보여 기본 1.6 배로 키운다(작물 폭 0.35 → 0.56 m).
         * @details 키트 모델의 바닥은 원점보다 0.05 아래다(Model Floor). 흙 윗면(Soil Top)에 얹을 때 배율만큼 올린다.
         */
        PROPERTY( Category = "Tile", DisplayName = "Model Scale", Tooltip = "Scale of the grown crop model", Min = 0.0 )
        float32 _modelScale{ 1.6f };
        PROPERTY( Category = "Tile", DisplayName = "Model Floor", Tooltip = "How far the kit model's base sits below its origin, per unit of scale", Min = 0.0, Units = m )
        float32 _modelFloor{ 0.05f };
        PROPERTY( Category = "Tile", DisplayName = "Soil Top", Tooltip = "Height of the soil block's top the crop stands on", Min = 0.0, Units = m )
        float32 _soilTop{ 0.08f };

        SW_TRANSIENT int32 _cropState; ///< 지금 그린 작물 상태(−1 이면 아직 없다)
    };
} // namespace sw
