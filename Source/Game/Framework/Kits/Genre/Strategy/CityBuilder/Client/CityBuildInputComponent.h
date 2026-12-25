/**
 * @file CityBuildInputComponent.h
 * @brief 도시 건설 키트의 클라이언트 쪽 입력 — 이 화면의 사람이 도구(도로 · 건물)를 고르고 포인터 아래 칸에 짓고 허물며 시간 · 현황 · 자동 계획 입력을 디렉터(`CityBuilderGameModeComponent`)의 명령으로 넘기고, 도시 알림을 소리로 냅니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_CityBuilder`, 전용 서버는 짓지 않는다). 디렉터의 명령과 읽기 API 만 쓰고 도시(규칙)를 직접 고치지 않는다.
 *          디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 언리얼의 PlayerController 자리다.
 *          명령은 틱 뒤 게임 스레드에서 낸다. 이 컴포넌트는 `PostUpdate` 라 디렉터 걸음 · 카메라 뒤에 돌아, 이번 프레임의 시점으로 칸을 고르고 지은 것은 다음 걸음부터 돈다.
 *          고른 도구는 이 화면 사람의 것이라 판 상태(디렉터)가 아니라 이 컴포넌트의 구간이다 — 세이브 · 핫 리로드는 넘기고 전용 서버의 판 상태에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Map/GameInputView.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CityBuilderGameModeComponent;
    struct CityBuildingDef;
    struct CityZoneDef;
    class GameModeInput;
    class GameObjectManager;

    /**
     * @class CityBuildInputComponent
     * @brief 이 화면의 도구 고르기와 짓기 · 허물기 입력입니다. 도구 번호는 0 이 도로, 그 뒤는 카탈로그 건물 순서, 마지막이 구역 순서입니다.
     */
    REFLECT( Category = "CityBuilder", DisplayName = "City Build Input",
             Tooltip = "Client side of a city: picks a tool and sends building, demolishing and speed input to the city game mode on the same object" )
    class SW_KIT_CLIENT_API CityBuildInputComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 도구 · 커서는 틱 뒤 게임 스레드에서만 바뀝니다 — 커서 뷰가 병렬 틱에서 읽어도 됩니다. */
        static constexpr bool kTickReadSafe = true;
        /** @brief 고른 도구를 코덱 상태 바이트로만 싣습니다(`io.reflected`) — 스냅숏 · 핫 리로드가 이 코덱으로 되돌린다. */
        static constexpr bool kStateBytesRoot = true;

        explicit CityBuildInputComponent( GameObject& owner );
        ~CityBuildInputComponent() override;

        /** @brief 틱 그룹은 뷰의 `PostUpdate` 입니다. 입력 액션이 맵에 모두 있는지 봅니다(빠지면 오류를 남기고 입력을 읽지 않는다). */
        void onBeginPlay() override;

        /** @brief 고른 도구를 씁니다(`ComponentStateCodec::captureObject`). */
        SW_DECLARE_STATE_IO_OR_REVERT();

        // ---- 커서 뷰 · 감시 값이 읽는 것 ----
        /** @brief 커서가 땅 위에 있으면 true 를 반환하고, @p outTile 과 @p outSize 에 타일과 고른 것의 크기(타일 수)를 채웁니다. */
        [[nodiscard]] bool tryGetCursor( int2& outTile, int32& outSize ) const;
        /** @brief 포인터 아래 땅 칸의 X · Z(도시 행)입니다. 포인터가 땅 밖이면 값이 없다. */
        FUNCTION( Watch = "City.CursorCellX", Tooltip = "Ground tile X under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellX() const;
        FUNCTION( Watch = "City.CursorCellZ", Tooltip = "Ground tile Z (city row) under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellZ() const;

    private:
        /** @brief 틱 뒤 게임 스레드: 알림을 소리로 내고, 시간이 흐르는 동안 입력을 명령으로 바꿉니다. */
        void updateInput( GameObjectManager& manager, CityBuilderGameModeComponent& director );
        void submitInput( const GameModeInput& inputMap, CityBuilderGameModeComponent& director );
        /** @brief 디렉터의 이번 걸음 알림을 소리로 냅니다. */
        void playStepEvents( const CityBuilderGameModeComponent& director ) const;
        void updateTool( const CityBuilderGameModeComponent& director, const GameModeInput& inputMap );
        /** @brief 포인터 아래 칸을 고릅니다. 카메라 리그가 없거나 땅 밖이면 커서가 없다. */
        void updateCursor( const GameObjectManager& manager, const CityBuilderGameModeComponent& director, const GameModeInput& inputMap );
        /** @brief 커서 칸에 고른 것을 짓습니다. */
        void placeSelected( CityBuilderGameModeComponent& director );
        /** @brief 고른 건물입니다. 도로 · 구역 도구면 nullptr 입니다. */
        const CityBuildingDef* findSelectedBuilding( const CityBuilderGameModeComponent& director ) const;
        /** @brief 고른 구역입니다. 구역 도구가 아니면 nullptr 입니다. */
        const CityZoneDef* findSelectedZone( const CityBuilderGameModeComponent& director ) const;

    private:
        PROPERTY( Category = "Scene", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent the pointer is picked through" )
        GameObjectHandle _cameraRig{};
        // ---- 입력 액션 — 이름은 입력 맵(팩의 묶음)의 액션이다. 모두 필수다 ----
        PROPERTY( Category = "Input Actions", DisplayName = "Place", Tooltip = "Builds the selected tool at the cursor; the road tool keeps laying while held" )
        hashed_string _placeAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Demolish", Tooltip = "Demolishes the building or the road at the cursor" )
        hashed_string _demolishAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Next Tool" )
        hashed_string _nextToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Previous Tool" )
        hashed_string _previousToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Road Tool" )
        hashed_string _roadToolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Toggle Auto Plan" )
        hashed_string _autoPlanAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Pause" )
        hashed_string _pauseAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Faster" )
        hashed_string _fasterAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Slower" )
        hashed_string _slowerAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Status", Tooltip = "Logs the city status" )
        hashed_string _statusAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Trade", Tooltip = "Opens the next neighbour trade deal, or closes all" )
        hashed_string _tradeAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Disaster", Tooltip = "Strikes the next disaster of the catalog" )
        hashed_string _disasterAction{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Select Sound" )
        hashed_string _selectSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Built Sound" )
        hashed_string _builtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Blocked Sound" )
        hashed_string _blockedSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Evolved Sound" )
        hashed_string _evolvedSound{};

        PROPERTY( Transient )
        int2 _cursorTile;
        PROPERTY( Transient )
        int32 _cursorSize; ///< 고른 것의 크기(타일 수)
        PROPERTY( RuntimeState, Watch = "City.Tool", Tooltip = "Selected build tool (0 road, then the catalog buildings in order)" )
        int32 _selectedTool{ 0 }; ///< 카탈로그 밖 번호는 다음 입력이 도로로 되돌린다
        PROPERTY( Transient )
        uint8 _bActionsValid : 1;
        PROPERTY( Transient )
        uint8                  _bCursorValid : 1;
        [[maybe_unused]] uint8 _reserved     : 6;
    };
} // namespace sw
