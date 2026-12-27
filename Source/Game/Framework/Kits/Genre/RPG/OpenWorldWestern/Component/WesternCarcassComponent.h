/**
 * @file WesternCarcassComponent.h
 * @brief 잡은 사냥감이 남긴 사체의 몸입니다. 기수가 들어(`GrabberComponent`) 말 곁으로 옮겨 싣기 전까지 사체를 쥐고 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCarcass.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WesternCarcassComponent
     * @brief 사체를 들어 옮기는 규칙(`WesternCatalog` 의 `<Haul>`)에서 사냥 자리(`WesternInteractionComponent::_carcassBody`)가 가리키는 몸입니다. 꺼진 채 사냥감 자리에 두면 잡힐 때 켜집니다.
     * @details 들기 · 놓기는 이 컴포넌트가 하지 않는다 — 오브젝트에 강체와 기수의 집을 수 있는 태그를 두면 `GrabberComponent` 가 한다. 든 채 말 곁에서 행동 버튼을 누르면 디렉터가 사체를
     *          무법자에게 넘기고(`WesternOutlaw::loadCarcass`) 이 몸을 끈다. 사체(등급 · 묵은 시간)는 씬 상태에 실린다.
     *          shortcut: 몸은 저작한 자리에서 켜진다, 서식지를 옮겨 다니는 사냥감에 쓰려면 잡은 자리로 옮긴다(강체 순간이동).
     */
    REFLECT( Category = "Western", DisplayName = "Western Carcass", Tooltip = "Body of a hunted animal: lies where the animal stood until the rider carries it to a horse" )
    class SW_KIT_API WesternCarcassComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WesternCarcassComponent );

        explicit WesternCarcassComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~WesternCarcassComponent() override = default;

        /** @brief 잡은 사체를 받아 오브젝트를 켭니다. 게임 스레드, 틱 밖에서 부릅니다. */
        void place( const WesternCarcass& carcass );
        /** @brief 사체를 비우고 오브젝트를 끕니다(말에 실었다). 게임 스레드, 틱 밖에서 부릅니다. */
        void clear();
        /** @brief 쥔 사체를 @p gameHours 만큼 묵힙니다(비었으면 아무것도 하지 않는다). */
        void addGameHours( float32 gameHours );

        bool                  hasCarcass() const { return _carcass._animalID.empty() == false; }
        const WesternCarcass& getCarcass() const { return _carcass; }

    private:
        PROPERTY( RuntimeState )
        WesternCarcass _carcass{}; ///< 동물 id 가 비면 쥔 사체가 없다
    };
} // namespace sw
