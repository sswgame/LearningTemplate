/**
 * @file MirrorControllerComponent.h
 * @brief 다른 폰의 의도를 그대로 따라 내는 조종자입니다(정신 조종 — 한 사람의 입력이 여러 몸을 함께 움직인다).
 * @details 따라 움직일 폰마다 조종자 오브젝트 하나를 두고 `Source` 에 조종하는 몸, `Possess At Start` 에 조종당하는 몸을 적습니다. `Link Range` 밖이면
 *          의도는 0 입니다(선다). 버튼은 스키마 순서의 비트라 두 폰의 버튼 순서가 같아야 합니다. 조종자는 등록 순서로 돌아 따라가는 몸이 한 틱 늦을 수 있습니다(결정적).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MirrorControllerComponent
     * @brief `_source` 오브젝트 폰의 이번 틱 의도를 쥔 폰에 냅니다.
     */
    REFLECT( Category = "Control", DisplayName = "Mirror Controller", Tooltip = "Makes the possessed pawn repeat another pawn's control intent while in range (mind control)" )
    class SW_GAME_API MirrorControllerComponent : public ControllerComponent
    {
    public:
        REFLECT_BODY();

        explicit MirrorControllerComponent( GameObject& owner );
        ~MirrorControllerComponent() override = default;

        void produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent ) override;

    private:
        PROPERTY( Category = "Mirror", DisplayName = "Source", Tooltip = "Object whose pawn intent is repeated" )
        GameObjectHandle _source{};
        PROPERTY( Category = "Mirror", DisplayName = "Link Range", Min = 0.0, Units = m, Tooltip = "The link holds while the pawns are this close; 0 always holds", Meta = "Shape=None" )
        float32 _linkRange{ 0.0f };
        PROPERTY( NoSave, ReadOnly )
        uint8 _bLinked{ SW_FALSE };
    };
} // namespace sw
