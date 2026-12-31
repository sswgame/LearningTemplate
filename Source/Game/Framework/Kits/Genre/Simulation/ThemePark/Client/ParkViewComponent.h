/**
 * @file ParkViewComponent.h
 * @brief 테마파크 키트의 클라이언트 쪽 — 손님 · 놀이기구 · 코스터 레일과 차량 모습(프리팹)을 세우고, 입력을 디렉터 명령으로 바꾸며, 코스터 탑승 시점을 카메라에 건다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_ThemePark`, 전용 서버는 짓지 않는다). 디렉터(`ParkGameModeComponent`)의 명령(`submit…`)과 읽기 API 만 쓰고 공원(규칙)을 직접
 *          고치지 않는다. 디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 모습 하나를 매 프레임 맞추는 일은 뷰 컴포넌트
 *          (`ParkGuestComponent`, `CoasterCarComponent`, `FlatRideComponent`)가 디렉터를 읽어 한다.
 *          하는 일은 모두 틱 뒤 게임 스레드에서 한다. 디렉터와 같은 `PrePhysics` 그룹이라 카메라 디렉터(`CameraDirectorComponent`, `PostPhysics` 틱 뒤)가 이번 프레임의 탑승 시점을 읽는다.
 *          세운 모습은 파생이라 상태에 들지 않는다(`SpawnLifetime::Derived`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/View/CameraFieldOfView.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CameraDirectorComponent;
    class CoasterTrain;
    class GameModeInput;
    class GameObject;
    class GameObjectManager;
    class MaterialInstance;
    class MeshComponent;
    class ParkGameModeComponent;

    /**
     * @class ParkViewComponent
     * @brief 공원의 모습과 조작입니다. 공원이 열리거나 복원되면(`getViewRevision`) 손님 풀과 지은 것을 모두 다시 세우고, 새로 지은 놀이기구는 그때 하나씩 세웁니다.
     * @details 손님은 최대 손님 수만큼 미리 세워 숨긴다(오브젝트를 매 프레임 만들고 지우지 않는다). 고른 배치는 이 컴포넌트가 들고(RuntimeState), 탑승 중인 코스터는 싣지 않는다.
     */
    REFLECT( Category = "ThemePark", DisplayName = "Park View",
             Tooltip = "Client side of a park: spawns the guest, ride and coaster views of the Park Game Mode on the same object, turns input into its commands and drives the coaster ride camera" )
    class SW_KIT_CLIENT_API ParkViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics; ///< 디렉터와 같은 그룹 — 카메라 디렉터(PostPhysics 틱 뒤)가 이번 프레임의 탑승 시점을 읽는다.

        /** @brief 손님 뷰(병렬 틱)가 남 읽기 길로 읽습니다 — 모습은 틱 뒤 게임 스레드(`updateView`)에서만 바뀌고 틱은 자기 칸만 쓴다. */
        static constexpr bool kTickReadSafe = true;

        explicit ParkViewComponent( GameObject& owner );
        ~ParkViewComponent() override;

        /** @brief 행복도 슬롯(0 초록, 1 노랑, 2 빨강)의 손님 모습을 반환합니다. 아직 없으면 비어 있습니다. */
        const shared_ptr<MaterialInstance>& getGuestVisual( int32 bucket ) const;
        /** @brief 행복도 슬롯의 색입니다(임포스터 카드 색 — 카드는 머티리얼 인스턴스를 보지 않는다). */
        const SRGBColor& getGuestColor( int32 bucket ) const;
        /** @brief 행복도에서 색 슬롯으로 바꿉니다. */
        static int32 computeHappinessBucket( float32 happiness );
        /** @brief HUD 에 적은 고른 손님의 생각입니다. 고른 손님이 없으면 None 입니다. */
        FUNCTION( Watch = "ThemePark.SelectedThought", Tooltip = "ParkGuestThought name shown for the selected guest" )
        ParkGuestThought getSelectedThought() const { return _selectedThought; }
        /** @brief 틸트 시프트 볼륨을 끕니다(그림을 견주는 자동화 시나리오용). */
        FUNCTION( DevCommand = "park.tiltshift.off", Tooltip = "Turns the tycoon tilt-shift look off in this park" )
        bool disableTiltShift()
        {
            _bTiltShift = SW_FALSE;
            return true;
        }

    protected:
        /** @brief 세운 모습을 모두 지웁니다(플레이 끝 · 다시 세울 때). 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 자리만 잡으면 되는 움직이지 않는 조각(길 · 입구 · 레일 · 승강장 · 기둥) 하나입니다. */
        struct RidePiece
        {
            const AssetRef<PrefabAsset>* _pPrefab{ nullptr }; ///< 이 컴포넌트의 프리팹 칸
            const utf8*                  _pName{ nullptr };
            float3                       _position{};
            float3                       _rotation{};
            optional<float3>             _scale{}; ///< 없으면 프리팹의 크기 그대로다
        };

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고, 모습을 맞추고, 탑승 시점을 카메라에 겁니다. */
        void updateView( GameObjectManager& manager, ParkGameModeComponent& director );
        void updateInput( const GameModeInput& input, ParkGameModeComponent& director );
        /** @brief 고른 배치를 다음 것으로 옮깁니다. */
        void selectNextRide( const ParkGameModeComponent& director );
        /** @brief 타고 있으면 내립니다. 아니면 고른 놀이기구(지었고 우리가 아니며 멈추지 않은 것)에, 없으면 첫 코스터에 탑니다. */
        void toggleRide( const ParkGameModeComponent& director );
        /** @brief 커서 자리에서 가장 가까운 손님을 고릅니다(닿는 손님이 없으면 고른 것을 풉니다). */
        void pickGuest( const GameModeInput& input, const ParkGameModeComponent& director );
        /** @brief 공원 안 손님을 번호 순서로 다음 것을 고릅니다. */
        void selectNextGuest( const ParkGameModeComponent& director );
        /** @brief 고른 손님의 상태 · 생각을 HUD 세 줄에 적습니다. 고른 손님이 없으면 비웁니다. */
        void updateGuestHUD( const ParkGameModeComponent& director );
        /** @brief 직원 · 쓰레기 · 동물의 모습을 시뮬레이션 자리에 맞춥니다. */
        void        syncMarkers( GameObjectManager& manager, const ParkGameModeComponent& director );
        void        placeMarkers( GameObjectManager& manager, vector<GameObjectHandle>& inoutListPool, const vector<float3>& listPosition, const AssetRef<PrefabAsset>& prefab, const float3& scale,
                                  const SRGBColor& color, const utf8* pName );
        void        updateTiltShift( GameObjectManager& manager ) const;
        static void logThoughts( const ParkGameModeComponent& director );
        /** @brief 공원이 바뀌었으면(`getViewRevision`) 모두 다시 세우고, 새로 지은 놀이기구를 세웁니다. */
        void syncViews( GameObjectManager& manager, const ParkGameModeComponent& director );
        /** @brief 손님 풀이 최대 손님 수에 닿을 때까지 프레임마다 몇 개씩 채웁니다. */
        void growGuestPool( GameObjectManager& manager, const ParkGameModeComponent& director );
        /** @brief 놀이기구 하나의 움직이는 모습(평지 놀이기구 · 차량)을 세우고, 길 · 입구 · 레일 · 기둥은 `_listPendingPiece` 에 쌓습니다. */
        void spawnRideView( GameObjectManager& manager, const ParkGameModeComponent& director, int32 placementIndex );
        void spawnCoasterView( GameObjectManager& manager, const CoasterTrain& train, int32 coasterIndex, float32 groundHeight );
        /** @brief 쌓인 조각을 이번 프레임의 스폰 예산만큼 세웁니다. 코스터 하나가 레일 백 개를 넘는다. */
        void spawnPendingPieces( GameObjectManager& manager );
        void addPath( const float3& from, const float3& to );
        /** @brief 프리팹 하나를 세우고 걷을 목록에 넣습니다. 프리팹을 읽지 못하면 nullptr 입니다. */
        GameObject* spawnView( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName );
        /** @brief 시승 시점을 카메라 리그에 겁니다. 타던 것이 멈추면(사고 · 고장 · 닫힘) 내립니다. */
        void updateCameraOverride( GameObjectManager& manager, const ParkGameModeComponent& director );

    private:
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _guestPrefab;
        PROPERTY( Category = "Prefabs", Tooltip = "Person mesh for staff; scale and colour are set by this view" )
        AssetRef<PrefabAsset> _staffPrefab;
        PROPERTY( Category = "Prefabs", Tooltip = "Placeholder for animals; scale and colour are set by this view" )
        AssetRef<PrefabAsset> _markerPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _carFrontPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _carPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _railPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _supportPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _stationPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _rideEntrancePrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _pathPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _flatRidePrefab;
        PROPERTY( Required, Category = "Look", DisplayName = "Happy Guest", Tooltip = "Guest colour at happiness 0.6 and above" )
        SRGBColor _happyColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Content Guest", Tooltip = "Guest colour at happiness 0.35 to 0.6" )
        SRGBColor _contentColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Unhappy Guest", Tooltip = "Guest colour below happiness 0.35" )
        SRGBColor _unhappyColor{};
        PROPERTY( Category = "Scene", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent the coaster ride view overrides" )
        GameObjectHandle _cameraRig{};
        PROPERTY( Category = "Scene", DisplayName = "Tilt Shift Volume", Tooltip = "Post process volume with the tilt-shift look; off while riding" )
        GameObjectHandle _tiltShiftVolume{};
        PROPERTY( Required, Category = "Look", DisplayName = "Staff Colour" )
        SRGBColor _staffColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Litter Colour" )
        SRGBColor _litterColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Animal Colour" )
        SRGBColor _animalColor{};
        PROPERTY( Required, Category = "Input", DisplayName = "Pick Action", Tooltip = "InputMap action that selects the guest under the cursor" )
        hashed_string _pickAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Guest Action" )
        hashed_string _nextGuestAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hire Handyman Action" )
        hashed_string _hireHandymanAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hire Mechanic Action" )
        hashed_string _hireMechanicAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hire Entertainer Action" )
        hashed_string _hireEntertainerAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hire Zookeeper Action" )
        hashed_string _hireZookeeperAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Build Exhibit Action" )
        hashed_string _buildExhibitAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Improve Exhibit Action" )
        hashed_string _improveExhibitAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Ride Action", Tooltip = "InputMap action that selects the next ride (all actions are required)" )
        hashed_string _nextRideAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Toggle Open Action", Tooltip = "InputMap action that opens or closes the selected ride" )
        hashed_string _toggleOpenAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Price Down Action", Tooltip = "InputMap action that lowers the selected ride's ticket price" )
        hashed_string _priceDownAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Price Up Action", Tooltip = "InputMap action that raises the selected ride's ticket price" )
        hashed_string _priceUpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fee Down Action", Tooltip = "InputMap action that lowers the entry fee" )
        hashed_string _feeDownAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fee Up Action", Tooltip = "InputMap action that raises the entry fee" )
        hashed_string _feeUpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Build Action", Tooltip = "InputMap action that builds the selected ride (the cheapest remaining one when it is already built)" )
        hashed_string _buildAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ride Action", Tooltip = "InputMap action that boards or leaves the selected coaster" )
        hashed_string _rideAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Thoughts Action", Tooltip = "InputMap action that logs what the guests think" )
        hashed_string _thoughtsAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Status Action", Tooltip = "InputMap action that logs the park status" )
        hashed_string _statusAction{};
        PROPERTY( Category = "Input", DisplayName = "Price Step", Tooltip = "Ticket price change per press", Min = 1 )
        int32 _priceStep{ 1 };
        PROPERTY( Category = "Input", DisplayName = "Entry Fee Step", Tooltip = "Entry fee change per press", Min = 1 )
        int32 _entryFeeStep{ 5 };
        PROPERTY( Category = "Coaster", DisplayName = "Car Count", Tooltip = "Cars in the coaster train", Min = 1 )
        uint32 _carCount{ 4 };
        PROPERTY( Category = "Coaster", DisplayName = "Model Scale", Tooltip = "Scale of the rail, support and car models", Min = 0.0 )
        float32 _modelScale{ 2.0f };
        PROPERTY( Category = "Ride Camera", DisplayName = "Eye Height", Min = 0.0, Units = m )
        float32 _rideEyeHeight{ 1.6f };
        PROPERTY( Category = "Ride Camera", DisplayName = "Field Of View", Min = CameraFieldOfView::kMinDegrees, Max = CameraFieldOfView::kMaxDegrees, Meta = "Shape=None" )
        Radians _rideFieldOfView{ Radians::fromDegrees( 85.0f ) };
        PROPERTY( Category = "Ride Camera", DisplayName = "Far Plane", Min = 1.0, Units = m )
        float32 _rideFarPlane{ 600.0f };
        PROPERTY( Category = "Coaster", DisplayName = "Rail Spacing", Tooltip = "Distance between rail pieces along the track", Min = 0.1, Units = m )
        float32 _railSpacing{ 2.0f };
        PROPERTY( Category = "Coaster", DisplayName = "Support Spacing", Tooltip = "Distance between supports along the track", Min = 0.1, Units = m )
        float32 _supportSpacing{ 8.0f };
        /**
         * @brief Kenney Coaster Kit 레일 모델의 모양입니다(키트 단위, Model Scale 을 곱하기 전). 키트는 열차 폭 0.7 이고 이 공원의 차 폭은 1.4 다.
         * @details 레일 조각은 시작점에서 +Z 로 Rail Piece Length 만큼 뻗고, 레일 윗면이 원점보다 Rail Top Depth 아래다(열차 바닥이 원점).
         *          그래서 레일은 트랙 점에서 `Model Scale × Rail Top Depth` 만큼 올려 윗면을 트랙 점에 맞추고, 차는 바닥을 트랙 점에 둔다.
         */
        PROPERTY( Category = "Coaster", DisplayName = "Rail Piece Length", Tooltip = "Length of one rail model along +Z, in kit units", Min = 0.1 )
        float32 _railPieceLength{ 4.0f };
        PROPERTY( Category = "Coaster", DisplayName = "Rail Top Depth", Tooltip = "How far the rail model's top sits below its origin, in kit units", Min = 0.0 )
        float32 _railTopDepth{ 0.7f };
        PROPERTY( Category = "Coaster", DisplayName = "Rail Bottom Depth", Tooltip = "How far the rail model's bottom sits below its origin, in kit units", Min = 0.0 )
        float32 _railBottomDepth{ 1.0f };
        PROPERTY( RuntimeState )
        int32 _selectedPlacement{ 0 };
        PROPERTY( Required, Category = "Sound", DisplayName = "Select Sound" )
        hashed_string _selectSound{};

        PROPERTY( NoSave, ReadOnly, Watch = "ThemePark.RidingPlacement", Tooltip = "Placement index being ridden, -1 for none" )
        int32 _ridingPlacement{ constant::InvalidIndex::kInt32 }; ///< 0 이상이면 그 배치의 놀이기구에 타고 있다
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listViewObject; ///< 세운 모습(걷을 목록)
        PROPERTY( NoSave )
        vector<RidePiece> _listPendingPiece; ///< 세울 조각. 앞에서 `_spawnedPieceCount` 개는 이미 세웠다
        PROPERTY( NoSave )
        size_t _spawnedPieceCount;
        PROPERTY( NoSave )
        vector<uint8> _listRideShown; ///< 배치 번호 → 모습을 세웠으면 SW_TRUE
        PROPERTY( NoSave )
        MaterialTintCache _tintCache; ///< 손님 · 평지 놀이기구 색(같은 색은 나눠 쓴다. 배치 키가 인스턴스다)
        PROPERTY( NoSave )
        shared_ptr<MaterialInstance> _arrGuestLook[3];
        PROPERTY( NoSave, ReadOnly, Watch = "ThemePark.SelectedGuest", Tooltip = "Id of the selected guest, 0 for none" )
        uint32 _selectedGuest{ 0 }; ///< 고른 손님 id(0 은 없음)
        PROPERTY( NoSave )
        ParkGuestThought _selectedThought{ ParkGuestThought::None }; ///< HUD 에 적은 생각
        PROPERTY( NoSave )
        uint8 _bTiltShift : 1;
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listStaffView{};
        PROPERTY( NoSave, ReadOnly, Watch = "ThemePark.StaffModelCount", Tooltip = "Staff drawn with a person mesh" )
        uint32 _staffModelCount{ 0 }; ///< 사람 메시로 그리는 직원 수(자리 표시 캡슐이면 0)
        PROPERTY( NoSave )
        int32 _guestPoolCount{ 0 }; ///< 지금까지 스폰한 손님 뷰 수
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listLitterView{};
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listAnimalView{};
        PROPERTY( NoSave )
        vector<float3> _listMarkerPosition{}; ///< `syncMarkers` 가 프레임마다 다시 채우는 그릇(할당을 되쓴다)
    };
} // namespace sw
