/**
 * @file FarmInteractionPointComponent.h
 * @brief 농부가 서서 쓰는 지점 하나(채집 · 낚시 · 광산 · 가공 장치 · 가축 · 마을 복구 · 가판대 · 과수 · 편지함 · 축제)의 씬 데이터입니다. 규칙은 `FarmLifeGameModeComponent` 가 돌린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 지점의 종류입니다. */
    ENUM()
    enum class FarmInteractionPointType : uint8
    {
        Forage,  ///< 채집
        Fishing, ///< 낚시터
        Mine,    ///< 광산 입구
        Machine, ///< 가공 장치. id 는 조리법의 `station`
        Animal,  ///< 가축. id 는 가축 id
        Project, ///< 마을 복구 게시판. id 는 사업 id
        Stall,   ///< 가판대. id 는 파는 아이템
        Kitchen, ///< 부엌. 가공 장치와 같되 요리 레벨이 오른다
        Orchard, ///< 과수 자리. 비었으면 묘목을 심고, 나무가 있으면 열매를 딴다
        Mailbox, ///< 편지함. 온 편지를 읽고 동봉한 것을 받는다
        Fair     ///< 축제 품평회. id 는 품평회 id
    };

    /**
     * @class FarmInteractionPointComponent
     * @brief 지점의 종류 · id · 잠금 플래그입니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Spot", Tooltip = "A place the farmer uses with the interact button" )
    class SW_KIT_API FarmInteractionPointComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit FarmInteractionPointComponent( GameObject& owner );
        ~FarmInteractionPointComponent() override;

        FarmInteractionPointType getType() const { return _type; }
        const hashed_string&     getSpotID() const { return _spotID; }
        const FlagName&          getRequiredFlag() const { return _requiredFlag; }

    private:
        PROPERTY( Category = "Spot", DisplayName = "Type" )
        FarmInteractionPointType _type{ FarmInteractionPointType::Forage };
        PROPERTY( Required, Category = "Spot", DisplayName = "Spot Id", Tooltip = "Id the rules key on (machine station, animal, project or stall item)" )
        hashed_string _spotID{};
        PROPERTY( FlagUse = "Read", Category = "Spot", DisplayName = "Required Flag", Tooltip = "Game flag that opens the spot; empty means always open" )
        FlagName _requiredFlag{};
    };
} // namespace sw
