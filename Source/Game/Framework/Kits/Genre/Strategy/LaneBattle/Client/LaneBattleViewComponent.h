/**
 * @file LaneBattleViewComponent.h
 * @brief 공격로 대전의 클라이언트 몫 — 입력 · 표지 · 겨눔 범위 · HUD 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LaneBattleViewComponent
     * @brief 공격로 대전의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 챔피언 · 건물 · 그 밖의 유닛 자리에 놓고, 겨눔 범위와 HUD 를 보입니다.
     * @details 겨눔은 마우스가 가리키는 땅이다(카메라가 없으면 가장 가까운 보이는 적). 대상 겨눔은 그 지점에서 가장 가까운 보이는 적이다.
     *          어빌리티 키를 누르고 있으면 범위를 보이고 떼면 쓴다(LoL 의 표시 뒤 빠른 시전). 밴픽에서는 Q 가 남은 첫 챔피언을 금지하거나 고르고, W 가 내 자리와 다음 자리를 바꾼다.
     *          상점 화면(상점 액션)이 열려 있으면 Q 가 다음 아이템, W 가 사기, E 가 팔기이고 어빌리티는 쓰지 않는다(LoL 의 상점 화면 · 추천 아이템).
     *          shortcut: 게임패드 겨눔은 없다(패드를 쓰는 동안은 포인터가 없어 가까운 적을 겨눈다). 패드 조작을 다듬을 때 오른쪽 스틱 겨눔을 더한다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Lane Battle View", Tooltip = "Client side of a lane battle: aims and sends input commands to the Lane Battle Game Mode, places unit markers, draws the range preview and the HUD" )
    class SW_KIT_CLIENT_API LaneBattleViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit LaneBattleViewComponent( GameObject& owner );
        ~LaneBattleViewComponent() override = default;

    private:
        void updateView( GameObjectManager& manager, LaneBattleGameModeComponent& director );
        void submitInput( const GameModeInput& input, LaneBattleGameModeComponent& director );
        void submitDraftInput( const GameModeInput& input, LaneBattleGameModeComponent& director ) const;
        void submitShopInput( const GameModeInput& input, LaneBattleGameModeComponent& director );
        /** @brief 상점 화면의 두 줄(아이템 목록, 선택한 아이템의 값 · 재료)을 씁니다. 추천은 살 수 있는 것 중 가장 비싼, 아직 없는 아이템입니다. */
        void                             writeShopLines( const LaneBattleMatch& match, int32 player, string& outList, string& outDetail ) const;
        void                             placeMarkers( GameObjectManager& manager, const LaneBattleMatch& match, int32 team );
        void                             placePreview( GameObjectManager& manager, const LaneBattleMatch& match, int32 player );
        void                             updateHUD( const LaneBattleMatch& match, int32 player );
        const AssetRef<MeshAssetFormat>& findUnitMesh( LaneUnitType type ) const;
        /** @brief 어빌리티 칸 @p slot(0 ~ `LaneBattleMatch::kCastWard`)을 쓰는 입력 액션입니다. 입력 읽기와 HUD 의 키 표기가 이 한 표를 쓴다. */
        const hashed_string& getCastAction( int32 slot ) const;

        static bool submitCommand( LaneBattleGameModeComponent& director, LaneCommandType type, int32 slot, int32 value, const float2& point, const hashed_string& id );
        /** @brief @p point 에 가장 가까운, @p team 이 보는 적입니다. @p origin 에서 겨눔 거리 밖은 보지 않습니다. */
        static int32 findAimTarget( const LaneBattleMatch& match, int32 team, const float2& origin, const float2& point );

    private:
        static constexpr float32 kHiddenHeight   = -10.0f; ///< 남는 표지를 두는 바닥 아래 높이
        static constexpr float32 kChampionHeight = 1.0f;
        static constexpr float32 kChampionWidth  = 1.2f;
        static constexpr float32 kChampionTall   = 2.0f;
        static constexpr float32 kBuildingWidth  = 2.0f;
        static constexpr float32 kBuildingTall   = 3.0f;
        static constexpr float32 kUnitWidth      = 0.6f;
        static constexpr float32 kUnitTall       = 0.8f;
        static constexpr float32 kHiddenSize     = 0.1f;
        static constexpr float32 kMoveLead       = 3.0f;  ///< 이동 입력 방향 앞에 목적지를 둘 거리(m)
        static constexpr float32 kAimRange       = 20.0f; ///< 이 안의 보이는 적을 겨눈다(m)
        static constexpr float32 kAimForward     = 4.0f;  ///< 겨눌 것이 없을 때 겨누는 앞쪽 거리(m)
        static constexpr float32 kPreviewHeight  = 0.05f;
        static constexpr float32 kPreviewPoint   = 1.0f; ///< 피해 범위가 없는 지점 · 자기 어빌리티의 표시 반지름(m)
        static constexpr int32   kNoSlot         = -1;

        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Cast Q Action" )
        hashed_string _qAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast W Action" )
        hashed_string _wAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast E Action" )
        hashed_string _eAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast R Action" )
        hashed_string _rAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Spell Action" )
        hashed_string _spellAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ward Action" )
        hashed_string _wardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Recall Action" )
        hashed_string _recallAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Buy Action", Tooltip = "Buys the first item the champion can afford" )
        hashed_string _buyAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Guard Action", Tooltip = "Raises the guard; the match judges guard and parry" )
        hashed_string _guardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Shop Action", Tooltip = "Opens and closes the shop screen" )
        hashed_string _shopAction{};
        PROPERTY( Category = "Scene", DisplayName = "Champion Markers", Tooltip = "Objects shown as the champions, in champion order" )
        vector<GameObjectHandle> _listChampionMarker{};
        PROPERTY( Category = "Scene", DisplayName = "Unit Markers", Tooltip = "Objects shown as the other living units; units beyond the count are not shown" )
        vector<GameObjectHandle> _listUnitMarker{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Minion Mesh", Tooltip = "Unit-box mesh a unit marker takes for a minion" )
        AssetRef<MeshAssetFormat> _minionMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Turret Mesh", Tooltip = "Unit-box mesh a unit marker takes for a turret" )
        AssetRef<MeshAssetFormat> _turretMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Nexus Mesh", Tooltip = "Unit-box mesh a unit marker takes for a nexus" )
        AssetRef<MeshAssetFormat> _nexusMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Monster Mesh", Tooltip = "Unit-box mesh a unit marker takes for a jungle monster" )
        AssetRef<MeshAssetFormat> _monsterMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Ward Mesh", Tooltip = "Unit-box mesh a unit marker takes for a ward" )
        AssetRef<MeshAssetFormat> _wardMesh{};
        PROPERTY( Category = "Scene", DisplayName = "Camera", Tooltip = "Fixed camera the pointer aim is read through" )
        GameObjectHandle _cameraObject{};
        PROPERTY( Category = "Scene", DisplayName = "Range Preview", Tooltip = "Object with an Area Indicator that shows the range of the held ability" )
        GameObjectHandle _previewObject{};

        PROPERTY( NoSave )
        float2 _aimPoint{}; ///< 마지막 입력의 겨눔 지점(판 좌표)
        PROPERTY( NoSave )
        int32 _aimSlot{ kNoSlot };
        PROPERTY( NoSave )
        int32 _bCursorAim{ 0 };
        PROPERTY( NoSave )
        int32 _bPreviewShown{ 0 };
        PROPERTY( NoSave )
        int32 _bShopOpen{ 0 };
        PROPERTY( NoSave )
        int32 _shopItem{ 0 };
    };
} // namespace sw
