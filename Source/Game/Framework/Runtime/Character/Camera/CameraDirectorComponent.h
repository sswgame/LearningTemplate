/**
 * @file CameraDirectorComponent.h
 * @brief 같은 오브젝트의 `CameraComponent` 를 데이터 프리셋과 블렌드로 움직이는 컴포넌트를 정의합니다.
 * @details 프리셋은 모드, 입력, 제약, 프레이밍, 충돌, 흔들림을 담는다.
 *          Cinemachine 의 가상 카메라와 Brain 의 블렌드, 언리얼의 카메라 모드에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirector.h"
#include "Game/Framework/Runtime/Character/Camera/CameraOcclusionFader.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPoseBlender.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/PhotoModeCamera.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CameraShakeRequest;
    struct InstanceCameraFade;

    class CameraComponent;
    class GameInputView;
    class ICameraCollisionProbe;
    class InputMap;
    class SceneCameraProbe;
    class SceneComponent;

    /** @brief 덮어쓸 원근 시점 하나입니다(`CameraDirectorComponent::ViewOverride`). */
    struct CameraViewOverride
    {
        float3  _position{}; ///< 씬 자리
        float3  _euler{};    ///< 피치, 요, 롤(라디안) — 롤은 쓰지 않는다
        float32 _fieldOfViewY{ 0.0f };
        float32 _farPlane{ 0.0f };
    };

    /**
     * @class CameraDirectorComponent
     * @brief 프리셋 카탈로그(`<CameraPresetCatalog>` XML)를 읽고, 켠 프리셋을 대상에 맞춰 계산하고 블렌드, 감쇠, 흔들림을 거쳐 같은 오브젝트의 카메라에 씁니다.
     * @details 카메라에는 틱 뒤에 쓴다. `TickGroup::PostPhysics` 에서는 입력만 읽고, 포즈 계산과 쓰기는 틱 뒤 게임 스레드로 미룬다(`executeOrDeferPostTick`).
     *          틱 중의 트랜스폼 쓰기는 틱이 끝나야 적용되므로, 틱 안에서 대상을 읽으면 한 프레임 늦은 위치를 따라간다.
     *          1인칭 프리셋이면 손에 든 총이 시점보다 한 프레임 앞서 흔들린다.
     *          틱 밖에서 부르면 바로 쓴다.
     *          이 그룹은 PostUpdate 보다 앞이라서, 이 카메라를 뷰 타깃으로 읽는 카메라 매니저(PostUpdate 에서 미룸)보다 먼저 돈다.
     *
     *          대상은 오브젝트 하나(`_target`)이거나 그룹(`_listGroupTarget`, 프레이밍의 그룹 맞추기)이다. 초점은 월드 위치이고, 요와 피치는 그 오브젝트가 보는 쪽이다.
     *          입력(`<Input>` 이 있는 프리셋)은 `InputSubsystem` 에서 읽는다.
     *          암 충돌(`<Collision>`)은 따로 준 질의(`setCollisionProbe`)가 없으면 씬의 물리(`SceneCameraProbe`)에 쓸어 본다. 대상 자신은 뺀다.
     *          가림(`<Occlusion>`)은 같은 질의로 피벗 높이의 대상 초점에서 카메라까지 가린 물체를 모아 그 물체와 자식 계층의 메시를 디더로 흐린다(`CameraOcclusionFader`, `MeshComponent::setCameraFade`).
     *          입력 맵 액션 `_cycleAction` 이 발동하면 카탈로그 순서로 다음 프리셋을 켠다(상황 프리셋은 건너뛴다). 순환 액션이 있는 디렉터는 플레이어가 시점을 고르는 카메라라서,
     *          고른 프리셋을 사용자 설정(`CameraUserSettings::saveChosenPreset`)에 쓰고 다음 시작에 그 프리셋에서 시작한다.
     *          선택 프리셋과 상황. 플레이어 · 코드가 고른 프리셋(`_selectedPreset`) 위에 켜진 상황(카탈로그 `<Context>` — 조준 · 탈것 · 실내)이 보일 프리셋을 정한다
     *          (`CameraPresetCatalog::resolveContextPreset`). 상황은 게임 코드가 `setContext` 으로 켜거나, 볼륨처럼 붙드는 컴포넌트가 있는 동안(`holdContext`),
     *          또는 데이터의 `action` 을 누르고 있는 동안 켜진다. 셋은 따로 들어서 하나가 끄는 것이 다른 쪽이 켠 것을 끄지 않는다.
     *          보일 프리셋이 바뀔 때만 켜므로(블렌드 표를 따른다) 코드가 `activatePreset` 으로 직접 켠 프리셋(킬캠)과 다투지 않는다.
     *          블렌드 없는 전환(컷)은 카메라에 컷 표시를 넣어서 렌더러가 TAA 기록을 버리게 한다.
     *          켠 프리셋과 블렌드 스택(진행, 입력이 돌린 각과 줌)은 `ComponentStateCodec` 계약(`serializeState` / `readState`)으로 저장한다.
     *          이 타입은 정의한 .cpp 가 `StatefulComponentAutoRegister` 로 등록해 모든 게임의 스냅샷에 실린다. 게임 인스턴스가 따로 등록하지 않는다.
     */
    REFLECT( Category = "Camera", DisplayName = "Camera Director", Tooltip = "Drives the camera on this object from data presets with blends, damping, framing and shake" )
    class SW_GAME_API CameraDirectorComponent : public Component
    {
    public:
        /**
         * @class ViewOverride
         * @brief 탑승 · 대화 카메라가 프레임마다 내는 원근 시점(`Fixed`) 요청입니다. 요청이 없는 틱이 오면 스스로 풀려, 덮은 쪽이 풀기를 잊을 수 없다.
         * @details 처음 덮어쓸 때 섞어 들어가고, 이어지는 요청은 값만 바꾼다(탑승 시점은 매 프레임 움직인다). 요청이 끊긴 틱에 덮어쓰기 전 프리셋으로 같은 블렌드를 따라 돌아간다.
         *          언리얼 `APlayerCameraManager` 가 프레임마다 뷰 타깃에 `CalcCamera` 를 묻는 것, 시네머신이 켜진 가상 카메라만 보는 것과 같다.
         */
        class SW_GAME_API ViewOverride
        {
        public:
            ViewOverride();

            /** @brief 이번 프레임의 시점을 요청합니다. 덮어쓰려는 쪽이 프레임마다 부릅니다. */
            void request( const CameraViewOverride& view );
            /** @brief 화면이 덮어쓴 시점이면 true 입니다. */
            bool isActive() const { return _bActive == SW_TRUE; }
            /** @brief 받은 요청이 있으면 @p director 에 켭니다. 처음이면 @p blend 로 섞어 들어가고, 덮어쓰는 동안이면 값만 바꿉니다. */
            void apply( CameraDirector& director, const BlendCurveDef& blend );
            /** @brief 지난 틱 뒤에 요청이 없었으면 덮어쓰기 전 프리셋으로 @p blend 를 따라 돌아갑니다. 덮지 않았으면 아무 일도 하지 않습니다. */
            void releaseIfNotRequested( CameraDirector& director, const CameraPresetCatalog& catalog, const BlendCurveDef& blend );
            /** @brief 틱이 요청을 다 썼습니다. 다음 틱까지 다시 요청하지 않으면 풀립니다. */
            void clearRequest() { _bRequested = SW_FALSE; }

        private:
            CameraPresetDef    _preset;       ///< 덮어쓴 시점의 고정 프리셋
            hashed_string      _returnPreset; ///< 풀 때 돌아갈 프리셋
            CameraViewOverride _request;      ///< 이번 틱까지 받은 시점 요청
            uint8              _bRequested : 1;
            uint8              _bActive    : 1;
        };

        /**
         * @class PhotoModeSession
         * @brief 포토 모드 한 번입니다. 디렉터 포즈 위에 덮는 자유 카메라와, 켜 있는 동안 쥐는 것(조작 맵 · 게임 시간 정지 · UI 레이어 숨김 · 컷 자리)을 함께 켜고 끕니다.
         * @details 디렉터는 UI 를 모르고, 레이어 숨김 창구(`IUILayerVisibility`)에 "이 레이어를 숨겨 달라" 는 요청만 건다 — 어느 레이어인지는 게임 데이터(속성)가 정한다.
         *          조작은 게임 입력 맵이 아니라 엔진의 포토 모드 입력 맵(`EngineDefaultAssets::_photoModeInputMap`)에서 읽는다. 그래서 게임마다 맵에 액션을 더하지 않아도 되고,
         *          켜 있는 동안 게임 입력 레이어를 막아 게임 키와 겹쳐도 부딪히지 않는다(늘 켜지는 레이어는 남는다 — 게임이 끄기 액션을 거기 둔다. 언리얼 Enhanced Input 이 포토 모드 동안 전용 매핑 컨텍스트를 추가하는 것과 같다).
         */
        class SW_GAME_API PhotoModeSession
        {
        public:
            PhotoModeSession();
            PhotoModeSession( const PhotoModeSession& )            = delete;
            PhotoModeSession& operator=( const PhotoModeSession& ) = delete;

            bool isActive() const { return _camera.isActive(); }
            /**
             * @brief @p pose 에서 시작하는 자유 카메라를 켭니다. 조작 맵을 읽지 못하면 오류를 남기고 아무것도 켜지 않은 채 false 입니다.
             * @param pCamera 디렉터가 쓰는 카메라입니다. 주 화면의 카메라면 켜진 컷(시퀀스 · 킬캠) 위에 컷 자리를 쥡니다.
             */
            [[nodiscard]] bool begin( const CameraPose& pose, UILayerMask hiddenLayers, GameObjectManager* pManager, CameraComponent* pCamera );
            /** @brief 자유 카메라를 끄고 쥔 것을 모두 놓습니다. 꺼 있으면 아무 일도 하지 않습니다. */
            void end();
            /** @brief 이번 프레임 조작을 자유 카메라에 넣습니다. 조절 값은 프레임마다 @p settings 에서 받습니다. */
            void updateInput( const PhotoModeSettings& settings, float32 unscaledDeltaTime );
            void applyWorldOffset( const float3& delta ) { _camera.applyWorldOffset( delta ); }
            /** @brief 켜 있으면 자유 카메라의 포즈, 아니면 @p pose 그대로입니다. */
            CameraPose makePose( const CameraPose& pose ) const { return _camera.makePose( pose ); }
            /** @brief 켜거나 끈 뒤 첫 쓰기면 true 입니다(컷 표시 — TAA 기록을 버린다). 한 번만 답합니다. */
            [[nodiscard]] bool consumeCut();

        private:
            PhotoModeCamera   _camera;
            PhotoModeControls _controls;  ///< 켜 있는 동안만 켜는 조작 맵과 게임 입력 막기
            Subscription      _pause;     ///< 게임 시간 정지 요청
            Subscription      _layerHide; ///< UI 레이어 숨김 요청(`IUILayerVisibility`)
            Subscription      _cutCamera; ///< 시퀀스 컷 · 킬캠 위에 쥔 컷 자리(`CameraRegistry::setCutCamera`)
            uint8             _bCutPending;
        };

        /**
         * @class OcclusionFade
         * @brief 카메라와 대상 사이를 가린 물체(`<Occlusion>`)와 카메라에 바짝 붙은 대상의 메시를 디더로 흐립니다. 흐린 오브젝트 목록을 쥐어, 끝날 때 흐린 것만 되돌린다.
         */
        class SW_GAME_API OcclusionFade
        {
        public:
            OcclusionFade();

            /** @brief 가림 페이드 상태입니다. 지금 흐린 물체와 그 불투명도입니다. */
            const CameraOcclusionFader& getFader() const { return _fader; }
            /**
             * @brief 카메라 @p cameraPosition 과 @p pivot 사이를 가린 물체를 모아 페이드를 한 걸음 나아가고 그 메시에 값을 씁니다. 방식이 None 이어도 흐린 물체가 남았으면 되돌립니다.
             * @param pProbe 가린 물체를 묻는 질의입니다. nullptr 이면 새로 모으지 않습니다(흐린 것은 되돌아온다).
             */
            void updateOccluders( const CameraOcclusionDef& def, const float3& pivot, const float3& cameraPosition, float32 deltaTime, const ICameraCollisionProbe* pProbe, const GameObjectManager* pManager );
            /** @brief 구멍 방식으로 흐린 물체가 남은 동안 대상 둘레 원(화면 자리 · 반지름 · 부드러움)입니다. 아니면 0 입니다. */
            float4 computeHole( const CameraOcclusionDef& def, const CameraPose& pose, float32 aspectRatio, const float3& pivot ) const;
            /** @brief 대상 @p pTarget 과 자식 계층의 메시를 @p opacity 로 흐립니다. 1 이거나 대상이 없으면 되돌립니다. */
            void applyNearFade( float32 opacity, const GameObject* pTarget, const GameObjectManager* pManager );
            /** @brief 흐린 물체를 모두 되돌리고 페이드 상태를 비웁니다(플레이가 끝날 때). */
            void release( const GameObjectManager* pManager );

        private:
            /**
             * @brief 가린 물체(`_occluderID`)의 계층에 든 오브젝트 하나입니다. 물체 집합이 바뀔 때만 계층을 걸어 모으고, 프레임마다 이 목록에 값을 쓴다.
             * @details 언리얼 SpringArm 투명 처리 · Cinemachine Deoccluder 가 액터 · 렌더러 묶음 단위로 흐리는 것과 같은 자리다 — 맞은 콜라이더의 오브젝트만 흐리면 자식 메시(벽 장식 · 상자 더미)가 남는다.
             */
            struct Occluder
            {
                uint64 _occluderID{ 0 }; ///< 질의에 닿은 물체(계층의 뿌리)
                uint64 _objectID{ 0 };   ///< 그 계층의 오브젝트(뿌리 자신 포함)
            };

            /**
             * @brief 가린 물체 @p root 와 그 자식 계층의 오브젝트를 @p inoutList 뒤에 더합니다. 이미 든 오브젝트(다른 가린 물체의 계층)는 그 아래까지 건너뛴다.
             * @details 물체 집합이 바뀔 때만 부른다. 들어온 뒤에 붙은 자식은 집합이 다시 바뀔 때까지 흐리지 않는다.
             */
            static void appendHierarchy( const GameObject& root, vector<Occluder>& inoutList );
            /** @brief @p listObject 의 메시에 카메라 페이드 @p fade 를 씁니다. 사라진 오브젝트는 건너뜁니다. */
            static void setFade( const vector<Occluder>& listObject, const InstanceCameraFade& fade, const GameObjectManager& manager );

        private:
            CameraOcclusionFader _fader;
            vector<uint64>       _listOccluderID; ///< 이번 프레임 가린 오브젝트 id(다시 쓴다)
            vector<Occluder>     _listObject;     ///< 흐린 물체와 그 자식 계층의 오브젝트(`_objectVersion` 이 페이드의 집합 번호와 다를 때만 다시 모은다)
            vector<Occluder>     _listNearObject; ///< 근접 디더가 흐린 대상 계층
            uint32               _objectVersion;  ///< `_listObject` 를 모은 때의 `CameraOcclusionFader::getSetVersion`
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CameraDirectorComponent );
        /** @brief 고른 프리셋 · 켜진 상황을 코덱 상태 바이트로만 싣습니다(`io.reflected`). 디렉터 스택은 손 본문이다. */
        static constexpr bool kStateBytesRoot = true;

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 대상이 앞 그룹에서 움직인 뒤 입력을 읽고, 포즈는 틱 뒤에 쓴다. 뷰 타깃으로 읽는 매니저(PostUpdate)보다 앞 그룹이다.

        explicit CameraDirectorComponent( GameObject& owner );
        ~CameraDirectorComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 초점 · 블렌드 스택 · 충격 · 포토 모드의 자리를 옮깁니다 — 화면이 옛 원점에서 감쇠로 끌려오지 않게. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 따라가는 대상(그룹이 아닌 하나)이 링크를 넘었으면 카메라도 함께 넘기고, 그 순간이동을 다음 틱이 다시 다루지 않게 합니다. */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

        /** @brief 프리셋을 카탈로그의 블렌드로 켭니다. 없는 id 면 false 입니다. */
        [[nodiscard]] bool activatePreset( const hashed_string& id );
        /**
         * @brief 상황 @p name 을 켜거나 끕니다. 보일 프리셋이 바뀌면 블렌드 표로 넘어갑니다. 켠 채 다시 켜거나 끈 채 다시 꺼도 같습니다.
         * @return 카탈로그에 그 상황이 없으면 오류를 남기고 false 입니다(게임 코드와 데이터의 이름이 어긋났다).
         */
        [[nodiscard]] bool setContext( const hashed_string& name, bool bActive );
        /**
         * @brief 컴포넌트 @p source 가 상황 @p name 을 붙듭니다. 놓을 때까지(`releaseContext`) 켜져 있고, 한 컴포넌트는 하나만 붙듭니다(다른 이름이면 바꾼다). 프레임마다 다시 불러도 됩니다.
         * @details 끄는 책임이 붙든 쪽마다 따로라 같은 상황을 여럿이 붙들면 마지막이 놓을 때 꺼지고, `setContext` 으로 켠 것은 그대로다(`setPostProcessOverlay` 와 같은 꼴).
         *          보일 프리셋은 다음 틱에 바뀐다. 카탈로그에 없는 이름은 바뀔 때 한 번 오류를 남긴다. 저장하지 않으므로 불러온 뒤에는 붙들던 쪽이 다시 붙든다.
         */
        void holdContext( const ComponentHandle& source, const hashed_string& name );
        /** @brief @p source 가 붙든 상황을 놓습니다. 붙든 것이 없으면 아무 일도 하지 않습니다. */
        void releaseContext( const ComponentHandle& source ) { _contexts.release( source ); }
        /** @brief 상황 @p name 이 켜져 있으면(코드가 켰거나 붙든 컴포넌트가 있거나 그 액션을 누르고 있다) true 입니다. */
        bool isContextActive( const hashed_string& name ) const;
        /** @brief 플레이어 · 코드가 고른 프리셋입니다. 보이는 프리셋(`getActivePresetID`)은 여기에 상황을 적용한 것입니다. */
        const hashed_string& getSelectedPresetID() const { return _selectedPreset; }
        /** @brief 화면이 지금 @p from 이라고 보고 켠 프리셋으로 @p blend 를 따라 섞습니다(`CameraDirector::blendFromPose`). 시네마틱에서 게임 카메라로 돌아올 때 씁니다. */
        void blendFromPose( const CameraPose& from, const BlendCurveDef& blend ) { _director.blendFromPose( from, blend ); }

        /** @brief 화면을 잠깐 덮는 원근 시점입니다(코스터 탑승 · 대화 샷). 처음 덮고 풀 때 `_overrideBlend` 로 섞습니다. */
        ViewOverride& viewOverride() { return _viewOverride; }
        /**
         * @brief 포토 모드를 켭니다. 게임 시간을 멈추고(`GameTimeScaleSubsystem::addPauseRequest`), `_photoHiddenUILayers` 속성이 정한 UI 레이어를 숨기고, 지금 포즈에서 시작하는 자유 카메라를 디렉터 포즈 위에 덮습니다.
         * @details 디렉터 상태(프리셋, 블렌드, 덮어쓴 시점)는 건드리지 않고 마지막 쓰기만 바꾼다. 그래서 끌 때 되돌릴 것은 `PhotoModeSession` 이 쥔 요청뿐이다.
         *          `viewOverride` 는 탑승 카메라가 매 프레임 내는 원근 전용 요청이라서 쓰지 않는다. 겹치면 끌 때 탑승 시점을 지운다.
         *          아직 포즈가 없거나(프리셋 없음) 이미 켜 있거나 조작 맵을 읽지 못하면(오류 로그) false 입니다.
         */
        [[nodiscard]] bool enterPhotoMode();
        /** @brief 포토 모드를 끕니다. 정지 요청을 풀고 디렉터 포즈로 컷합니다. 꺼 있으면 아무 일도 하지 않습니다. */
        void                    exitPhotoMode();
        const PhotoModeSession& photoMode() const { return _photoMode; }
        /** @brief 활성 씬에서 화면 시점을 모는 디렉터(`findViewDirector`)가 포토 모드인지입니다. 씬이나 그 디렉터가 없으면 값이 없다. 대상 없이 읽는 감시 값이라 정적이다. */
        FUNCTION( Watch = "PhotoMode.Active", Tooltip = "1 while the camera director that drives the view is in photo mode, else 0" )
        static optional<bool> findViewDirectorPhotoMode();
        /**
         * @brief 화면 점 아래의 땅(y 가 @p groundHeight) 점을 구합니다. 지금 낸 포즈(블렌드 중이면 섞인 포즈)와 카메라 화면 비율로 광선을 쏩니다.
         * @details 디렉터는 PostPhysics 틱 뒤에 포즈를 쓰므로, 앞 그룹(PrePhysics)에서 부르면 지난 프레임의 시점이다. 땅과 만나지 않으면 false 입니다.
         */
        [[nodiscard]] bool tryGetGroundPoint( const float2& mouseNormalized, float32 groundHeight, float3& outPoint ) const;

        /**
         * @brief `ComponentStateCodec` 계약입니다. 켠 프리셋과 블렌드 스택을 디렉터의 본문(`CameraDirector::serializeState`)으로 놓습니다.
         * @details 읽기는 프리셋을 id 로 다시 찾으므로 카탈로그가 선 뒤(`onBeginPlay`)에만 된다. 그 전 바이트는 `_restore` 가 들고 있다가 카탈로그를 읽은 뒤 연다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 시작 뒤에 되돌린 스택으로 카메라를 바로 맞춥니다. */
        void onStateApplied( bool bRestored ) override;

        /**
         * @brief @p manager 에서 플레이어 @p playerIndex 의 화면 시점을 모는 디렉터입니다. 없으면 nullptr 입니다.
         * @details 그 플레이어의 카메라 매니저가 뷰 타깃으로 삼은 디렉터가 먼저다(분할 화면은 플레이어마다 하나). 매니저가 없는 씬의 플레이어 0 은 게임 시점 카메라(`CameraRole::Game`)에 있거나
         *          어느 매니저의 뷰 타깃인 것 하나를 고른다 — 둘 이상이면 오류를 남기고 nullptr 이다(등록 순서로 고르지 않는다, `ComponentRegistry::findUnique`).
         */
        static CameraDirectorComponent* findViewDirector( const GameObjectManager& manager, uint32 playerIndex = 0 );
        /** @brief 씬 칸이 가리키는 카메라 리그 오브젝트 @p rig 의 디렉터입니다. 칸이 비었거나 오브젝트 · 디렉터가 없으면 nullptr 입니다. 뷰가 초점 · 커서 점 · 시점 덮기에 쓴다(뷰마다 찾는 두 줄을 다시 적지 않는다). */
        static CameraDirectorComponent* findOnObject( GameObjectManager& manager, const GameObjectHandle& rig );
        /** @brief 어느 플레이어의 화면이든 모는 디렉터인지입니다(게임 시점 카메라에 있거나 카메라 매니저의 뷰 타깃). 캡처 카메라의 디렉터는 아니다. */
        [[nodiscard]] bool isViewDirector( const GameObjectManager& manager ) const;

        /** @brief 카메라가 따라갈 오브젝트입니다. 비우면 초점은 `_focusPoint` 이고 요와 피치는 0 입니다. */
        void                    setTarget( const GameObjectHandle& target ) { _target = target; }
        const GameObjectHandle& getTarget() const { return _target; }
        /** @brief @p object 를 따라가는지입니다(대상이거나 함께 담는 그룹의 하나). */
        [[nodiscard]] bool isFollowing( GameObjectHandle object ) const;
        /**
         * @brief 대상 오브젝트가 없을 때의 초점(월드)을 정하고, 이동 키가 옮긴 팬을 비웁니다. 그러면 화면 가운데가 @p point 가 됩니다.
         * @details 직교 시점 게임의 디렉터가 앞 그룹(PrePhysics)에서 부른다(선택한 유닛으로 가기, 농부 따라가기). 디렉터는 PostPhysics 틱 뒤에 읽는다.
         */
        void setFocusPoint( const float3& point );
        /** @brief 초점을 미는 입력 맵 액션(2D 벡터)을 바꿉니다. 같은 게임에서 모드마다 다른 키로 밀 때 씁니다(관전은 WASD 도 받는다). */
        void setPanAction( const hashed_string& action ) { _panAction = action; }
        /**
         * @brief 시작 프리셋(선택 프리셋)을 @p id 로 정합니다. 이미 시작했으면 그 프리셋으로 끊어 바꿉니다(컷). 상황은 적용하지 않습니다(다음 상황 변화부터 적용).
         * @details 게임 디렉터가 `onGameStarted` 에서 부른다. 그래서 오브젝트의 시작 순서가 어느 쪽이어도 같은 프리셋에서 시작한다.
         *          시작 전에는 카탈로그가 없어 id 를 대어 보지 못하고, 시작할 때 없는 id 면 알린다(`onBeginPlay`).
         */
        void startWithPreset( const hashed_string& id );
        /** @brief 화면에 함께 담을 오브젝트 그룹입니다. 프레이밍의 그룹 맞추기에 쓰며, 비어 있지 않으면 대상(`_target`) 대신 그룹을 따라갑니다. */
        void setGroupTargets( const vector<GameObjectHandle>& listTarget ) { _listGroupTarget = listTarget; }
        /** @brief 암 충돌 질의를 정합니다. 수명은 부르는 쪽이 쥐며, nullptr 이면 씬의 물리(`SceneCameraProbe`)를 씁니다. */
        void setCollisionProbe( const ICameraCollisionProbe* pProbe ) { _pExternalProbe = pProbe; }
        /** @brief 입력을 읽을지 정합니다. 자동 플레이와 테스트는 끕니다. */
        void setInputEnabled( bool bEnabled ) { _bReadInput = bEnabled; }
        /** @brief 충격을 더합니다. 원점과 모양을 받으며, 폭발이나 착지에 씁니다. */
        void addImpulse( const CameraImpulseDef& def, const float3& origin ) { _director.addImpulse( def, origin ); }
        /** @brief 시야각 킥(+, 달리기나 부스트)이나 줌 펀치(-, 사격이나 착탄)를 더합니다. */
        void addFieldOfViewKick( const CameraFieldOfViewKickDef& def ) { _director.addFieldOfViewKick( def ); }
        /** @brief 출처 @p source 의 후처리 덧칠을 가중치 @p weight 로 정합니다(0 이하이면 뺀다). 지역의 화면 반응이 쓴다(`CameraDirector::setPostProcessOverlay`). */
        void setPostProcessOverlay( const ComponentHandle& source, const PostProcessSettings& values, float32 weight ) { _director.setPostProcessOverlay( source, values, weight ); }

        const hashed_string& getActivePresetID() const { return _director.getActivePresetID(); }
        /** @brief 보이는 프리셋 id 의 글입니다(없으면 `none`). */
        FUNCTION( Watch = "CameraDirector.ActivePreset", Tooltip = "Preset the target's camera director shows (selected preset with contexts applied); none without one" )
        string describeActivePreset() const;
        /** @brief 고른 프리셋 id 의 글입니다(없으면 `none`). */
        FUNCTION( Watch = "CameraDirector.SelectedPreset", Tooltip = "Preset the player or code chose on the target's camera director (before contexts); none without one" )
        string describeSelectedPreset() const;
        /** @brief 맨 위 층(보이는 프리셋)의 블렌드 가중치입니다(`CameraDirector::getBlendWeight`). 블렌드 중이 아니면 1 입니다. */
        FUNCTION( Watch = "CameraDirector.BlendWeight", Tooltip = "Blend weight of the target's camera director toward its active preset (1 when not blending)" )
        float32 getBlendWeight() const { return _director.getBlendWeight(); }
        /** @brief 지금 포즈(블렌드 중이면 섞인 포즈)의 세로 시야각(도)입니다. */
        FUNCTION( Watch = "CameraDirector.FieldOfView", Tooltip = "Vertical field of view of the target's camera director pose in degrees (blended)" )
        float32              getFieldOfViewDegrees() const;
        const OcclusionFade& occlusion() const { return _occlusion; }
        /** @brief 지금 흐린(불투명도 1 미만) 가린 물체 수입니다. 자식 계층은 세지 않는다(가림 질의에 닿은 물체만). */
        FUNCTION( Watch = "CameraDirector.OccluderCount", Tooltip = "Objects the target's camera director fades because they hide its target (opacity below 1)" )
        uint32 countFadedOccluders() const;
        /** @brief 가린 물체 중 가장 낮은 불투명도입니다. 흐린 물체가 없으면 1 입니다. */
        FUNCTION( Watch = "CameraDirector.OccluderOpacity", Tooltip = "Lowest opacity among the objects the target's camera director fades (1 when none)" )
        float32 findLowestOccluderOpacity() const;
        /** @brief 포즈 자리에서 따라가는 오브젝트 자리까지의 거리(m)입니다. 1인칭은 0 에 가깝고 3인칭은 암 길이다. 대상이 없거나 씬 컴포넌트가 없으면 값이 없다. */
        FUNCTION( Watch = "CameraDirector.TargetDistance", Tooltip = "Distance in m from the target's camera director pose to the object it follows (0 in first person, the arm in third person)" )
        optional<float32> findTargetDistance() const;
        /** @brief 같은 오브젝트의 카메라에 건 가림 구멍의 반지름(화면 높이 비율, 구멍이 없으면 0)입니다. 카메라 컴포넌트가 없으면 값이 없다. */
        FUNCTION( Watch = "CameraDirector.OcclusionHoleRadius", Tooltip = "Radius of the occlusion hole on the target's camera as a fraction of the screen height (0 when none)" )
        optional<float32> findOcclusionHoleRadius() const;
        /** @brief 프리셋 카탈로그입니다(공유 캐시의 한 벌, 경로가 없거나 읽지 못했으면 빈 표). */
        const CameraPresetCatalog& getCatalog() const { return *_pCatalog; }

        /** @brief 틱 안에서 미룬 포즈 계산이 있으면 합니다(`CameraSystem` 이 늦은 틱 뒤 게임 스레드에서 부른다, 테스트도 부른다). */
        void resolvePendingCamera();

    protected:
        /** @brief 씬의 카메라 디렉터 목록(`ComponentRegistry`)에 등록합니다. "이 오브젝트를 따라가는 디렉터"를 씬 전체를 훑지 않고 찾을 수 있습니다. */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /**
         * @class ContextActivation
         * @brief 켜진 상황 가운데 저장하지 않는 것(컴포넌트가 붙든 것 · 액션을 누르고 있는 것)과, 상황을 적용해 마지막으로 켠 프리셋입니다. 보일 프리셋이 바뀐 때를 가립니다.
         * @details 코드가 켠 상황(`_listContext`)과 고른 프리셋(`_selectedPreset`)은 상태 바이트의 칸이라 컴포넌트에 남기고 인자로 받는다.
         */
        class ContextActivation
        {
        public:
            /** @brief @p source 가 @p name 을 붙듭니다. 이미 그 이름을 붙들고 있으면 false 입니다. */
            [[nodiscard]] bool hold( const ComponentHandle& source, const hashed_string& name );
            void               release( const ComponentHandle& source );
            /** @brief 붙든 컴포넌트가 있거나 액션을 누르고 있으면 true 입니다. */
            bool isHeld( const hashed_string& name ) const;
            /** @brief 상황 액션(`<Context action>`)을 누르고 있는 상황을 모읍니다. @p pInput 이 nullptr(입력을 읽지 않음)이면 비웁니다. */
            void collectPressed( const CameraPresetCatalog& catalog, const GameInputView* pInput );
            /** @brief 켜진 상황(@p listContext + 붙든 것 + 누른 것)을 @p selectedPreset 에 적용한 프리셋입니다. 지난번과 같으면 값이 없습니다(직접 켠 프리셋과 다투지 않는다). */
            [[nodiscard]] optional<hashed_string> updateShownPreset( const CameraPresetCatalog& catalog, const hashed_string& selectedPreset, const vector<hashed_string>& listContext );
            /** @brief 코드나 저장한 상태가 프리셋을 직접 정했습니다. 빈 이름이면 다음 `updateShownPreset` 이 다시 풉니다. */
            void setShownPreset( const hashed_string& preset ) { _shownPreset = preset; }

        private:
            /** @brief 컴포넌트 하나가 붙들고 있는 상황입니다. */
            struct Hold
            {
                ComponentHandle _source{}; ///< 붙든 컴포넌트
                hashed_string   _name{};   ///< 붙든 상황 이름
            };

            hashed_string         _shownPreset{};       ///< 상황을 적용해 마지막으로 켠 프리셋
            vector<Hold>          _listHold{};          ///< 컴포넌트가 붙든 상황
            vector<hashed_string> _listPressed{};       ///< 이번 프레임 액션을 누르고 있는 상황
            vector<hashed_string> _listActiveScratch{}; ///< 켜진 상황을 합치는 자리(프레임마다 새로 할당하지 않게 다시 쓴다)
        };

        /** @brief 대상이 지난 계산 뒤 순간이동했는지 가립니다. 읽는 자리(`SceneTeleportCursor`)는 그것을 읽은 대상에만 맞아 둘을 함께 바꾼다. */
        class TargetTeleportTracker
        {
        public:
            /** @brief @p target 의 루트 @p root 가 지난번 뒤로 순간이동했으면 그 방식입니다. 새로 잡은 대상이 그 전에 한 순간이동은 이 카메라의 일이 아니라 값이 없습니다. */
            optional<TeleportType> consume( const GameObjectHandle& target, const SceneComponent& root );

        private:
            GameObjectHandle    _target{}; ///< `_cursor` 가 마지막에 본 대상
            SceneTeleportCursor _cursor{};
        };

        /** @brief 이번 계산의 대상 정보입니다. @p pTarget 은 `findTarget` 이 이 프레임에 한 번 찾은 대상입니다(nullptr 이면 `_focusPoint` 를 씁니다). */
        CameraTarget computeTarget( const GameObject* pTarget ) const;
        /** @brief 따라가는 대상(`_target`) 오브젝트입니다. 매니저 밖이거나 사라졌으면 nullptr 입니다. */
        const GameObject* findTarget() const;
        /** @brief @p pTarget 이 지난 계산 뒤 순간이동했으면 디렉터에 알립니다(`CameraDirector::onTargetTeleported`). */
        void consumeTargetTeleport( const GameObject* pTarget );
        /** @brief 카탈로그에 상황 @p name 이 있는지입니다. 없으면 오류를 남깁니다. */
        [[nodiscard]] bool isKnownContext( const hashed_string& name ) const;
        /** @brief 켜진 상황(코드 + 붙든 컴포넌트 + 누르고 있는 액션)을 선택 프리셋에 적용하고, 보일 프리셋이 지난번과 다르면 켭니다. */
        void refreshContextPreset();
        /** @brief 이번 프레임 입력을 `InputSubsystem` 에서 모읍니다. 켠 프리셋이 받는 것만 쓰입니다. 리플레이를 트는 동안은 읽지 않는다(`ControlSystem::findLiveInput`). */
        void collectInput( float32 deltaTime );
        /**
         * @brief 켠 프리셋이 받는 조작(둘러보기, 줌, 팬, 회전)의 액션이 입력 맵에 없으면 프리셋마다 한 번 알립니다.
         * @details 맵에 없는 액션 질의는 로그 없이 0 이다. 그래서 액션 이름을 바꾸면 그 프리셋의 조작이 조용히 멈춘다. 받지 않는 조작의 액션은 없어도 된다.
         */
        void warnMissingPresetActions( const InputMap& inputMap, const CameraInputDef& inputDef );

        /** @brief 씬의 흔들림 채널이 카메라 충격을 요청했습니다(카메라 매니저 없이 도는 게임도 흔들린다). */
        void onCameraShakeRequested( const CameraShakeRequest& request );
        /** @brief 포즈 계산과 쓰기를 합니다(게임 스레드, 틱 밖 — 암 충돌이 물리를 쓸어 본다). */
        void resolveCamera();
        /**
         * @brief 켠 프리셋의 `<Occlusion>` 으로 가린 물체와, 대상 초점에 바짝 붙었을 때의 대상(`CameraOcclusionDef::computeNearOpacity`)을 흐립니다.
         *        구멍 방식이면 대상 둘레 원을 @p inoutPose 의 `_occlusionHole` 에 적는다(포즈를 카메라에 쓸 때 함께 간다).
         */
        void updateOcclusion( float32 deltaTime, const CameraTarget& target, const ICameraCollisionProbe* pProbe, const GameObjectManager* pManager, CameraPose& inoutPose );
        /** @brief 시작 프리셋을 고릅니다. 순환 액션이 있으면 플레이어가 고른 프리셋(카탈로그에 있을 때), 아니면 `_initialPreset`, 그것도 아니면 첫 프리셋을 씁니다. */
        hashed_string resolveStartPreset() const;
        /** @brief 대상에게 1인칭(머리를 주 화면에서 감춤)을 알립니다. 앞 대상에게는 되돌립니다. 빈 핸들이면 되돌리기만 합니다. 틱 밖에서만 부릅니다. */
        void setHeadHiddenTarget( const GameObjectHandle& target );
        /**
         * @brief 선택 프리셋을 카탈로그 순서로 다음 것(상황 프리셋은 건너뛴다)으로 바꾸고, 켜진 상황을 적용한 프리셋을 켭니다. 마지막 다음은 처음입니다.
         * @return 새 선택 프리셋 id 입니다. 고를 프리셋이 없으면 빈 id 입니다.
         */
        hashed_string     activateNextPreset();
        const CameraPose& getPose() const { return _director.getPose(); }
        /** @brief 시간을 흘려 포즈를 구하고 같은 오브젝트의 카메라에 씁니다. 틱 안이면 카메라 시스템(`CameraSystem`)이 늦은 틱 뒤에 한 번 쓰고, 틱 밖이면 바로 보입니다. */
        FUNCTION( TestCallable )
        void updateCamera( float32 deltaTime );

    private:
        PROPERTY( Category = "Camera", DisplayName = "Presets", Tooltip = "Camera preset XML (<CameraPresetCatalog>)" )
        AssetRef<CameraPresetCatalog> _catalogPath;
        PROPERTY( Category = "Camera", DisplayName = "Initial Preset", Tooltip = "Preset active at begin play; empty uses the first preset" )
        CatalogKey<CameraPresetDef> _initialPreset{};
        PROPERTY( Category = "Camera", DisplayName = "Target", Tooltip = "Object the presets follow (focus = its world position, yaw / pitch = its facing)" )
        GameObjectHandle _target{};
        PROPERTY( Category = "Camera", DisplayName = "Group Targets", Tooltip = "Objects framed together (group framing); empty follows Target" )
        vector<GameObjectHandle> _listGroupTarget{};
        PROPERTY( Category = "Camera", DisplayName = "Focus Point", Tooltip = "World focus used when there is no Target (top-down rigs: the panned ground point)", Units = m )
        float3 _focusPoint{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Camera", DisplayName = "Cycle Preset Action", Tooltip = "InputMap action that switches to the next preset in catalog order (empty: none)" )
        hashed_string _cycleAction{};
        PROPERTY( Category = "Camera", DisplayName = "Pan Action", Tooltip = "InputMap action (2D vector) that pans presets with a pan speed; missing from the map: no pan" )
        hashed_string _panAction{ CommonInputActions::kCameraPan };
        PROPERTY( Category = "Camera", DisplayName = "Rotate Action", Tooltip = "InputMap action (1D axis, Pressed) whose sign steps presets with a rotate step" )
        hashed_string _rotateAction{ CommonInputActions::kCameraRotate };
        PROPERTY( Category = "Camera", DisplayName = "Look Action", Tooltip = "InputMap action (2D movement, e.g. mouse delta) that orbits presets with a look sensitivity" )
        hashed_string _lookAction{ CommonInputActions::kCameraLook };
        PROPERTY( Category = "Camera", DisplayName = "Look Hold Action", Tooltip = "InputMap action held to orbit presets that look only while held" )
        hashed_string _lookHoldAction{ CommonInputActions::kCameraLookHold };
        PROPERTY( Category = "Camera", DisplayName = "Zoom Action", Tooltip = "InputMap action (1D axis, wheel notches; up is closer) that zooms presets with a zoom step" )
        hashed_string _zoomAction{ CommonInputActions::kCameraZoom };
        PROPERTY( Category = "Photo Mode", DisplayName = "Settings", Tooltip = "Photo mode free camera speeds, zoom and exposure limits" )
        PhotoModeSettings _photoSettings{};
        PROPERTY( Category = "Photo Mode", DisplayName = "Hidden UI Layers",
                  Tooltip = "UI layers hidden while photo mode is on (HUD, in-game menus, notifications by default); the engine only provides the layer visibility request, the game data decides which layers" )
        UILayerMask _photoHiddenUILayers;
        PROPERTY( Category = "Camera", DisplayName = "Override Blend", Tooltip = "Blend into and out of a view override (ride camera)" )
        BlendCurveDef _overrideBlend{};
        PROPERTY( Category = "Camera", DisplayName = "One Take Blend", Min = 0.0, Units = s,
                  Tooltip = "Above 0 no preset change cuts: cuts become a blend of this length (single-shot camera)" )
        Duration _oneTakeBlend{};
        PROPERTY( Category = "Sequencer", DisplayName = "Field Of View Override", Min = 0.0, Max = CameraFieldOfView::kMaxDegrees,
                  Tooltip = "Vertical field of view a sequencer value track keys on top of the preset; 0 keeps the preset's" )
        Radians _fieldOfViewOverride{};
        PROPERTY( Category = "Sequencer", DisplayName = "Focus Distance Override", Min = 0.0,
                  Tooltip = "Focus distance a sequencer value track keys on top of the preset; 0 keeps the preset's", Units = m )
        float32 _focusDistanceOverride{ 0.0f };
        PROPERTY( Category = "Sequencer", DisplayName = "Exposure Offset", Tooltip = "Exposure compensation a sequencer value track adds to the preset's", Meta = "Units=EV" )
        float32 _exposureOffset{ 0.0f };

        PROPERTY( NoSave )
        ViewOverride _viewOverride;
        PROPERTY( NoSave )
        PhotoModeSession _photoMode;

        SharedAssetRef<CameraPresetCatalog> _pCatalog; ///< 공유 캐시의 한 벌(`SharedAssetCache<CameraPresetCatalog>`). 경로가 없으면 빈 표다
        PROPERTY( CustomSave )
        CameraDirector _director;
        PROPERTY( NoSave )
        CameraImpulseListener _channelImpulse;    ///< 흔들림 채널의 충격. 이 카메라를 뷰 타깃으로 읽는 매니저가 있으면 매니저가 더하므로 쓰지 않는다(두 번 더하지 않는다)
        Subscription          _shakeSubscription; ///< 흔들림 채널 구독(플레이 동안)
        PROPERTY( CustomSave )
        DeferredStateRestore         _restore; ///< 시작 전에 받은 상태. 카탈로그를 읽은 뒤 연다
        const ICameraCollisionProbe* _pExternalProbe;
        PROPERTY( NoSave )
        unique_ptr<SceneCameraProbe> _pSceneProbe; ///< 씬 물리 질의(따로 준 질의가 없을 때). 쥐고 프레임마다 다시 걸어 닿음 버퍼를 다시 쓴다
        PROPERTY( NoSave )
        OcclusionFade _occlusion;
        PROPERTY( NoSave, ReadOnly, Watch = "CameraDirector.NearOpacity", Tooltip = "Pixels kept of the followed target by the near-camera dither (1 when off)" )
        float32 _nearOpacity{ 1.0f };
        PROPERTY( NoSave )
        hashed_string _inputCheckedPresetID; ///< 액션을 입력 맵에 대어 본 마지막 프리셋(`warnMissingPresetActions`)
        PROPERTY( RuntimeState )
        hashed_string _selectedPreset{}; ///< 플레이어 · 코드가 고른 프리셋(상황 적용 전)

        PROPERTY( RuntimeState )
        vector<hashed_string> _listContext{}; ///< 코드가 켠 상황(`setContext`)
        PROPERTY( NoSave )
        ContextActivation _contexts;
        PROPERTY( NoSave )
        GameObjectHandle _headHiddenTarget; ///< 머리를 감추게 한 대상(`setHeadHiddenTarget`)
        PROPERTY( NoSave )
        TargetTeleportTracker _targetTeleport;
        PROPERTY( NoSave )
        float32 _pendingDeltaTime; ///< 틱이 모은 시간. 미룬 계산이 쓴다
        PROPERTY( Category = "Camera", DisplayName = "Read Input", Tooltip = "Feed the look, zoom, pan and rotate actions to presets with an <Input> section" )
        uint8 _bReadInput : 1;
        PROPERTY( NoSave )
        uint8 _bResolvePending : 1; ///< 틱 안에서 계산을 미뤘다 — 카메라 시스템이 늦은 틱 뒤에 푼다. 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
    };
} // namespace sw
