/**
 * @file WesternWildlifeComponent.h
 * @brief 사냥터의 동물 무리입니다(레드 데드 2 의 사냥감 재등장 · 생태). 잡힌 동물은 날이 지나면 돌아오고, 포식자가 있으면 줄고, 먹이가 떨어지면 무리가 서식지를 옮깁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WesternAnimalDef;

    /** @brief 무리가 머무는 서식지 하나입니다. 먹이는 무리마다 따로 셉니다. */
    REFLECT()
    struct SW_KIT_API WesternHabitat
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "World position the herd gathers at", Units = m )
        float3 _position{};
        PROPERTY( Min = 0, Tooltip = "Most food the habitat holds (also the starting food)" )
        int32 _foodMax{ 0 };
        PROPERTY( Min = 0, Tooltip = "Food regrown per day" )
        int32 _foodPerDay{ 0 };
    };

    /** @brief 하루 계산의 규칙 값입니다. */
    struct WesternHerdRules
    {
        int32 _foodPerAnimal{ 0 };
        int32 _predationDays{ 0 }; ///< 0 이면 포식이 없다
        int32 _minLiving{ 0 };
        int32 _regrowDays{ 1 };
    };

    /** @brief 하루 계산이 읽고 고치는 무리 상태입니다. */
    struct WesternHerdState
    {
        vector<int32> _listFood{}; ///< 서식지마다 남은 먹이
        int32         _living{ 0 };
        int32         _used{ 0 }; ///< 잡혀서 돌아올 수 있는 수
        int32         _habitat{ 0 };
        int32         _returnProgress{ 0 };
        int32         _predationProgress{ 0 };
        int32         _migrationCount{ 0 };
    };

    /**
     * @class WesternWildlifeComponent
     * @brief 씬에서 `_animal` 을 잡는 사냥 자리(`WesternInteractionComponent`)를 한 무리로 보고 날짜가 바뀔 때 생태를 하루씩 돌립니다.
     * @details 하루는 먹고, 잡아먹히고(`_predator` 사냥 자리가 남아 있으면 `_predationDays` 마다 한 마리), 먹이가 자라고, 다음 날 몫이 모자라면 먹이가 가장 많은
     *          서식지로 옮기고, 먹이가 남아 있으면 돌아오는 차례입니다. 남은 수가 `_minLiving` 보다 적으면 한 마리가 돌아오는 데 두 배가 걸립니다.
     *          서식지가 없는 무리는 먹이 · 이동 없이 돌아오기만 합니다. 날짜는 씬의 판 상태(`GameStateComponent`)입니다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Wildlife", Tooltip = "A herd of hunt spots: returns over days, loses animals to predators, moves between habitats for food" )
    class SW_KIT_API WesternWildlifeComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit WesternWildlifeComponent( GameObject& owner );
        ~WesternWildlifeComponent() override = default;

        void onTick( TickContext& context ) override;

        FUNCTION( Watch = "Wildlife.Living", Tooltip = "Animals of this herd still to be hunted" )
        int32 getLivingCount() const { return countLiving( _animal.key() ); }
        FUNCTION( Watch = "Wildlife.Habitat", Tooltip = "Index of the habitat the herd is in" )
        int32 getHabitatIndex() const { return _habitat; }

    private:
        friend struct WesternWildlifeComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 씬의 오늘 날짜까지 생태를 돌리고 사냥 자리에 옮깁니다. */
        void advanceToToday( GameObjectManager& manager );
        /** @brief 무리의 사냥 자리를 지금 서식지에 모읍니다. */
        void placeHerd( GameObjectManager& manager );
        /** @brief @p animal 을 잡는 자리 가운데 아직 잡을 수 있는 수입니다. */
        int32 countLiving( const hashed_string& animal ) const;
        /** @brief 지난 날 @p elapsedDays 동안 돌아오는 마릿수입니다. 다음 마리까지 쌓인 날은 @p inoutProgress 에 남깁니다. */
        static int32 computeReturns( int32 living, int32 used, int32 minLiving, int32 regrowDays, int32 elapsedDays, int32& inoutProgress );
        /** @brief 무리의 생태를 @p elapsedDays 일 돌립니다. 하루씩 계산하므로 한 번에 건너뛰어도 결과가 같습니다. */
        static void computeDays( const vector<WesternHabitat>& listHabitat, const WesternHerdRules& rules, bool bPredators, int32 elapsedDays, WesternHerdState& inoutState );

    private:
        PROPERTY( Category = "Wildlife", DisplayName = "Animal", Tooltip = "<Animal id> in the western catalog" )
        CatalogKey<WesternAnimalDef> _animal{};
        PROPERTY( Category = "Wildlife", DisplayName = "Regrow Days", Min = 1 )
        int32 _regrowDays{ 2 };
        PROPERTY( Category = "Wildlife", DisplayName = "Min Living", Min = 0, Tooltip = "Fewer living animals than this and the herd recovers at half speed" )
        int32 _minLiving{ 2 };
        PROPERTY( Category = "Ecology", DisplayName = "Predator", Tooltip = "<Animal id> whose living hunt spots prey on this herd; empty for none" )
        CatalogKey<WesternAnimalDef> _predator{};
        PROPERTY( Category = "Ecology", DisplayName = "Predation Days", Min = 0, Tooltip = "Days between two animals lost to predators; 0 for none" )
        int32 _predationDays{ 0 };
        PROPERTY( Category = "Ecology", DisplayName = "Food Per Animal", Min = 0 )
        int32 _foodPerAnimal{ 1 };
        PROPERTY( Category = "Ecology", DisplayName = "Habitats", Tooltip = "Places the herd can live; the first is where it starts" )
        vector<WesternHabitat> _listHabitat{};
        PROPERTY( Category = "Ecology", DisplayName = "Spacing", Min = 0, Units = m, Tooltip = "Gap between animals after the herd moves" )
        float32 _spacing{ 3.0f };

        PROPERTY( RuntimeState, Min = 0 )
        int32 _seenDay{ 0 }; ///< 마지막으로 본 날 + 1(0 은 아직 없음 — 시계는 0 일부터다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _progressDays{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _predationProgress{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _habitat{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _migrationCount{ 0 };
        PROPERTY( RuntimeState )
        vector<int32> _listFood{};
        PROPERTY( NoSave )
        int32 _placedCount{ 0 }; ///< 자리를 옮겨 놓은 이동 횟수. 저장하지 않아 불러온 뒤에는 다시 놓는다
    };
} // namespace sw
