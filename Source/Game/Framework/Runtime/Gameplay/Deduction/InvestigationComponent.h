/**
 * @file InvestigationComponent.h
 * @brief 추리 어드벤처의 조사 파트입니다: 장소를 옮겨 지점을 살피고, 인물에게 증거를 보이고, 두 증거를 이어 결론을 냅니다.
 * @details 규칙만 갖고 글 · 증거는 같은 오브젝트의 `DialogueRunnerComponent` 가 갖는다(지점 하나가 대화 그래프 노드 하나). 장소 · 지점 · 조합은 씬의 칸이다.
 *          역전재판의 탐정 파트와, 검사 편의 "논리"(두 사실을 이어 새 사실을 얻는다)를 본떴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ClueBoard.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DialogueRunnerComponent;

    /** @brief 조사할 장소 하나입니다. */
    REFLECT()
    struct SW_GAME_API InvestigationLocation
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Location id" )
        hashed_string _id{};
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Display name or localization key" )
        string _name;
        PROPERTY( Tooltip = "Scene object shown while the player is here" )
        GameObjectHandle _object{};
    };

    /** @brief 장소에서 살필 지점(또는 말을 걸 인물) 하나입니다. */
    REFLECT()
    struct SW_GAME_API InvestigationSpot
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Spot id" )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Location the spot is in" )
        hashed_string _location{};
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Display name or localization key" )
        string _name;
        PROPERTY( Min = 1, Tooltip = "Dialogue graph node that plays when the spot is examined" )
        uint32 _node{ 0 };
        PROPERTY( Tooltip = "Evidence that has to be in the court record before the spot shows (empty: always)" )
        hashed_string _requires{};
    };

    /** @brief 인물에게 증거를 보였을 때의 반응입니다. `_evidence` 가 비면 그 인물의 다른 모든 증거 반응입니다. */
    REFLECT()
    struct SW_GAME_API InvestigationReaction
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Spot id of the person" )
        hashed_string _spot{};
        PROPERTY( Tooltip = "Evidence shown (empty: any other evidence)" )
        hashed_string _evidence{};
        PROPERTY( Min = 1, Tooltip = "Dialogue graph node that plays" )
        uint32 _node{ 0 };
    };

    /** @brief 두 증거를 이어 얻는 결론 하나입니다. */
    REFLECT()
    struct SW_GAME_API InvestigationDeduction
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "First evidence" )
        hashed_string _first{};
        PROPERTY( Required, Tooltip = "Second evidence" )
        hashed_string _second{};
        PROPERTY( Min = 1, Tooltip = "Dialogue graph node that plays; its grant adds the conclusion" )
        uint32 _node{ 0 };
    };

    /** @brief 조사 진행(지금 장소 · 살핀 지점)을 갖는 컴포넌트입니다. */
    REFLECT( Category = "Gameplay", DisplayName = "Investigation", Tooltip = "Locations, spots to examine, people to show evidence to" )
    class SW_GAME_API InvestigationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InvestigationComponent );
        static constexpr bool kStateBytesRoot = true;

        PROPERTY( Category = "Investigation", Tooltip = "Places; the first is where the investigation starts" )
        vector<InvestigationLocation> _listLocation{};
        PROPERTY( Category = "Investigation", Tooltip = "Spots and people" )
        vector<InvestigationSpot> _listSpot{};
        PROPERTY( Category = "Investigation", Tooltip = "What people say when shown evidence" )
        vector<InvestigationReaction> _listReaction{};
        PROPERTY( Category = "Investigation", Tooltip = "Pairs of evidence that lead to a conclusion" )
        vector<InvestigationDeduction> _listLogic{};

        explicit InvestigationComponent( GameObject& owner );
        ~InvestigationComponent() override = default;

        void onBeginPlay() override;
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

        /** @brief 장소를 옮깁니다. 없는 장소이거나 대화 중이면 false 입니다. */
        FUNCTION( DevCommand = "investigation.move", Tooltip = "Move to a location" )
        bool move( string_view locationID );
        /** @brief 지금 장소의 지점을 살핍니다(대화가 열리고 살핀 곳이 됩니다). */
        FUNCTION( DevCommand = "investigation.examine", Tooltip = "Examine a spot here" )
        bool examine( string_view spotID );
        /** @brief 지금 장소의 인물에게 증거를 보입니다. 정해진 증거면 true, 다른 증거 반응이면 false 입니다. */
        FUNCTION( DevCommand = "investigation.show", Tooltip = "Show evidence to a person here" )
        bool show( string_view spotID, string_view evidenceID );
        /** @brief 가진 두 증거를 잇습니다. 결론이 있는 짝이면 true 입니다. */
        FUNCTION( DevCommand = "investigation.connect", Tooltip = "Connect two court record entries" )
        bool connect( string_view firstID, string_view secondID );

        const hashed_string& getLocation() const { return _location; }
        FUNCTION( Watch = "Investigation.Location", Tooltip = "Id of the current location" )
        string getLocationText() const { return string( _location.c_str() ); }
        FUNCTION( Watch = "Investigation.Examined", Tooltip = "1 when the spot given as key has been examined" )
        bool isExamined( const hashed_string& spotID ) const { return _examined.hasClue( spotID ); }
        FUNCTION( Watch = "Investigation.Remaining", Tooltip = "Spots open at this location and not examined yet" )
        uint32 countRemaining() const;
        /** @brief 지금 장소에서 보이는 지점입니다(필요 증거를 가진 것). */
        void collectOpenSpots( vector<const InvestigationSpot*>& outListSpot ) const;

    private:
        /** @brief 사람을 기다리는 줄이 없는 러너입니다. 없거나 대화 중이면 nullptr 입니다. */
        DialogueRunnerComponent* findIdleRunner() const;
        const InvestigationSpot* findOpenSpot( const hashed_string& spotID ) const;
        /** @brief 지금 장소의 오브젝트만 켭니다. */
        void showLocation();

    private:
        PROPERTY( RuntimeState )
        hashed_string _location{};
        PROPERTY( RuntimeState )
        ClueBoard _examined{}; ///< 살핀 지점 id
    };
} // namespace sw
