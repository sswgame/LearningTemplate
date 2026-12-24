/**
 * @file WesternWildlifeComponent.h
 * @brief 사냥터의 동물 개체 수입니다(레드 데드 2 의 사냥감 재등장). 잡은 동물은 날이 지나면 돌아오고, 너무 많이 잡으면 더디게 돌아옵니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WesternAnimalDef;

    /**
     * @class WesternWildlifeComponent
     * @brief 씬에서 `_animal` 을 잡는 사냥 자리(`WesternDeedComponent`)를 한 무리로 보고 날짜가 바뀔 때 되살립니다.
     * @details 남은 수가 `_minLiving` 보다 적으면 한 마리가 돌아오는 데 두 배가 걸립니다. 날짜는 씬의 판 상태(`GameStateComponent`)입니다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Wildlife", Tooltip = "Brings hunted animals back as days pass; overhunting slows it down" )
    class SW_KIT_API WesternWildlifeComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit WesternWildlifeComponent( GameObject& owner );
        ~WesternWildlifeComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 지난 날 @p elapsedDays 동안 돌아오는 마릿수입니다. 다음 마리까지 쌓인 날은 @p inoutProgress 에 남깁니다. */
        static int32 computeReturns( int32 living, int32 used, int32 minLiving, int32 regrowDays, int32 elapsedDays, int32& inoutProgress );

        FUNCTION( Watch = "Wildlife.Living", Tooltip = "Animals of this herd still to be hunted" )
        int32 getLivingCount() const;

    private:
        /** @brief 날짜 @p day 까지 되살립니다. */
        void advanceTo( GameObjectManager& manager, int32 day );

    private:
        PROPERTY( Category = "Wildlife", DisplayName = "Animal", Tooltip = "<Animal id> in the western catalog" )
        CatalogKey<WesternAnimalDef> _animal{};
        PROPERTY( Category = "Wildlife", DisplayName = "Regrow Days", Min = 1 )
        int32 _regrowDays{ 2 };
        PROPERTY( Category = "Wildlife", DisplayName = "Min Living", Min = 0, Tooltip = "Fewer living animals than this and the herd recovers at half speed" )
        int32 _minLiving{ 2 };

        PROPERTY( RuntimeState, Min = 0 )
        int32 _seenDay{ 0 }; ///< 마지막으로 본 날 + 1(0 은 아직 없음 — 시계는 0 일부터다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _progressDays{ 0 };
    };
} // namespace sw
