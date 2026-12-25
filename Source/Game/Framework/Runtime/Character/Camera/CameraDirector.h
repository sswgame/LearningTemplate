/**
 * @file CameraDirector.h
 * @brief 매 프레임의 카메라 포즈를 내는 순수 상태 기계를 정의합니다.
 * @details 활성 프리셋, 모드 상태, 블렌드 스택, 감쇠, 흔들림을 시간으로 굴린다. 컴포넌트와 씬은 모른다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPoseBlender.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"
#include "Game/Framework/Runtime/Character/Camera/CameraUserSettings.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class TeleportType : uint8;

    struct SceneLinkTransform;

    class Archive;
    class ICameraCollisionProbe;

    /**
     * @class CameraDirector
     * @brief 프리셋을 켜고(`activatePreset`) 입력을 넣고(`applyInput`) 시간을 흘리면(`step`), 모드, 감쇠, 블렌드, 흔들림을 거친 포즈를 줍니다.
     * @details 켠 프리셋은 블렌드 스택에 쌓인다. Cinemachine 의 중첩 블렌드와 같은 방식이다.
     *          스택의 맨 위가 지금 프리셋이고, 아래 층은 위 층이 다 섞일 때까지 대상을 계속 따라간다(살아 있는 쪽, 자기 모드 상태로).
     *          블렌드 도중에 다시 켜면 진행 중인 블렌드가 멈추지 않고 그대로 섞이며, 그 섞인 결과에서 새 프리셋으로 섞어 간다.
     *          그래서 켠 순간 화면이 튀지 않고, 나가던 블렌드의 움직임도 살아 있다.
     *          층이 `kMaxLayerCount` 를 넘으면 가장 아래 둘을 그 순간의 섞인 포즈로 고정해 하나로 합친다.
     *          층이 다 섞이면(가중치 1) 그 아래 층은 버린다.
     *          감쇠, 손떨림, 머리 흔들림은 층마다의 포즈에 적용한다. 새로 켠 프리셋은 감쇠 없이 그 위치에서 시작한다.
     *          사용자 설정(`setUserSettings`)의 시야각은 층의 모드가 1인칭이나 3인칭일 때 감쇠 전 포즈에 적용하고, 흔들림 배율은 손떨림과 충격에 적용한다.
     *          충격(`addImpulse`)은 섞인 포즈 위에 마지막으로 더한다.
     *          처음 켠 프리셋(아직 낸 포즈가 없다)과 컷 블렌드는 스택을 비우고 바로 붙는다.
     *          포즈를 내던 중의 컷은 `consumeCut` 이 한 번 알리며, 렌더러의 컷 신호로 쓴다.
     *          스택(프리셋 id, 블렌드 진행, 입력이 돌린 상태)은 `writeState` / `readState` 로 저장한다.
     */
    REFLECT( DevOnly )
    class SW_GAME_API CameraDirector
    {
    public:
        REFLECT_BODY( DevOnly );

        /** @brief 블렌드 스택의 최대 층 수입니다. 넘치면 가장 아래 둘을 고정 포즈 하나로 합칩니다. */
        static constexpr uint32 kMaxLayerCount = 4;

        CameraDirector();

        /** @brief 카탈로그의 프리셋을 켭니다. 블렌드는 `catalog.getBlend( 지금 프리셋, id )` 로 구합니다. 없는 id 면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool activatePreset( const CameraPresetCatalog& catalog, const hashed_string& id );
        /** @brief 카탈로그의 프리셋을 @p blend 로 켭니다. 블렌드 표는 무시합니다. */
        [[nodiscard]] bool activatePreset( const CameraPresetCatalog& catalog, const hashed_string& id, const BlendCurveDef& blend );
        /** @brief 정의를 그대로 켭니다. 카탈로그 밖의 프리셋(시퀀서나 코드로 만든 것)에 쓰며, 모드 상태는 새로 시작합니다. */
        void activatePreset( const CameraPresetDef& def, const BlendCurveDef& blend );
        /** @brief 켠 프리셋의 값만 바꿉니다. 블렌드와 모드 상태는 그대로 두며, 리그가 매 프레임 바뀌는 값(덮어쓴 탑승 시점)을 넣을 때 씁니다. */
        void refreshActivePreset( const CameraPresetDef& def );
        /**
         * @brief 화면이 지금 @p from 이라고 보고, 거기서 켠 프리셋으로 @p blend 를 따라 섞습니다. 스택의 다른 층은 버립니다.
         * @details 다른 카메라가 그리던 화면(시네마틱 컷의 마지막 포즈, 게임 카메라)에서 이 디렉터로 넘어올 때 쓴다. 언리얼의 시퀀스 블렌드 아웃과 같다.
         *          켠 프리셋이 없으면 아무것도 하지 않는다. 컷 블렌드면 그대로 붙는다.
         */
        void blendFromPose( const CameraPose& from, const BlendCurveDef& blend );

        /** @brief 이번 프레임의 입력을 켠 프리셋의 모드 상태에 넣습니다(`CameraModeState::applyInput`). */
        void applyInput( const CameraModeInput& input, float32 deltaTime );
        /** @brief 암 충돌 질의를 정합니다. 수명은 부르는 쪽이 쥐며, nullptr 이면 쓸어 보지 않습니다. */
        void setCollisionProbe( const ICameraCollisionProbe* pProbe ) { _pProbe = pProbe; }
        /** @brief 충격을 더합니다. 원점과 형태를 받으며, 충격을 받는 위치는 카메라입니다. */
        void addImpulse( const CameraImpulseDef& def, const float3& origin ) { _impulseListener.addImpulse( def, origin ); }
        /** @brief 시야각 킥(+)이나 줌 펀치(-)를 더합니다. 섞인 포즈의 시야각과 직교 높이에 마지막으로 곱합니다. */
        void addFieldOfViewKick( const CameraFieldOfViewKickDef& def ) { _fieldOfViewKickListener.addKick( def ); }
        /**
         * @brief 출처 컴포넌트 @p source 의 후처리 덧칠을 가중치 @p weight(0..1)로 정합니다. 출처가 오브젝트면 한 몸의 덧칠 둘(독 · 늪)이 서로를 지운다. 0 이하이면 뺍니다. 섞인 포즈의 후처리 위에 출처를 정한 순서로 섞는다.
         * @details 지역의 화면 반응(독가스 · 유황 · 늪 — `TagPostProcessComponent`)이 쓴다. 가중치를 올리고 내리는 것(페이드)은 출처가 하고, 디렉터는 프레임마다 받은 값만 섞는다.
         *          스택(저장 상태)에 넣지 않는다 — 출처가 프레임마다 다시 정한다. 언리얼 PostProcessVolume 의 BlendWeight · 유니티 Volume weight 와 같은 자리다.
         */
        void setPostProcessOverlay( const ComponentHandle& source, const PostProcessSettings& values, float32 weight );
        /**
         * @brief 다음 `step` 부터 쓸 사용자 설정(시야각, 흔들림 배율, 머리 흔들림)을 정합니다. 기본값은 바꾸지 않은 상태입니다.
         * @details 디렉터는 전역 변수를 읽지 않는다. 컴포넌트가 `CameraUserSettings::makeFromGlobalVariables` 로 읽어 넣고, 테스트는 값을 직접 넣는다.
         */
        void setUserSettings( const CameraUserSettings& settings ) { _userSettings = settings; }
        /**
         * @brief 원테이크 연출입니다. 0 보다 크면 화면이 이미 있는 동안의 컷 전환을 이 길이의 SmoothStep 블렌드로 바꿉니다(컷 신호가 나지 않는다). 0 이면 끕니다.
         * @details 갓 오브 워처럼 처음부터 끝까지 끊지 않는 화면을 데이터의 블렌드 표에 맡기지 않고 디렉터가 지킨다(표에 빠진 짝이 컷이 되는 일이 없다).
         */
        void setOneTakeBlend( Duration duration ) { _oneTakeBlend = duration; }

        /** @brief 시간을 흘리고 이번 프레임의 포즈를 반환합니다. 켠 프리셋이 없으면 지난 포즈를 그대로 반환하며, 처음에는 기본값입니다. */
        const CameraPose& step( float32 deltaTime, const CameraTarget& target );

        /**
         * @brief 스택(층마다 프리셋 id, 블렌드, 진행, 감쇠한 포즈, 입력이 돌린 상태)을 씁니다. 첫 값은 형식 표와 버전입니다.
         * @details 프리셋 본문은 쓰지 않는다. 읽을 때 카탈로그에서 다시 찾고, 카탈로그에 없는 층(코드로 만든 프리셋)은 마지막 포즈로 고정해 둔다.
         */
        void writeState( Archive& outArchive ) const
        {
            StateIO io( outArchive );
            const_cast<CameraDirector*>( this )->serializeState( io, nullptr );
        }
        /** @brief `writeState` 의 바이트로 스택을 복원합니다. 형식이 맞지 않거나 잘렸으면 false 이고 지금 상태는 그대로입니다. */
        [[nodiscard]] bool readState( Archive& archive, const CameraPresetCatalog& catalog )
        {
            StateIO io( archive );
            serializeState( io, &catalog );
            return io.isOk();
        }
        /** @brief 쓰기와 읽기를 함께 적은 본문입니다. 읽을 때는 @p pCatalog 가 필수이고 쓸 때는 쓰지 않습니다(프리셋 정의는 id 로 다시 찾는다). */
        void serializeState( StateIO& io, const CameraPresetCatalog* pCatalog );

        const hashed_string&   getActivePresetID() const { return getActivePreset()._id; }
        const CameraPresetDef& getActivePreset() const;
        bool                   hasActivePreset() const { return _listLayer.empty() == false && _listLayer.back()._bFrozen == SW_FALSE; }
        /** @brief 아래 층으로부터 섞이는 중인 층이 있으면 true 입니다. */
        bool isBlending() const { return _listLayer.size() > 1; }
        /** @brief 블렌드 스택의 층 수입니다. 섞는 중이 아니면 1 이고, 켠 프리셋이 없으면 0 입니다. */
        uint32 getLayerCount() const { return static_cast<uint32>( _listLayer.size() ); }
        /** @brief 맨 위 층(지금 프리셋)의 블렌드 가중치입니다. 0 이 아래 층들이고 1 이 지금 프리셋이며, 블렌드 중이 아니면 1 입니다. */
        float32           getBlendWeight() const;
        const CameraPose& getPose() const { return _outputPose; }
        bool              hasPose() const { return _bHasPose == SW_TRUE; }
        /** @brief 켠 프리셋의 모드 상태입니다. 입력이 돌린 각, 줌, 팬, 암 길이를 담습니다. 켠 프리셋이 없으면 빈 상태입니다. */
        CameraModeState&       getModeState();
        const CameraModeState& getModeState() const;
        /** @brief 블렌드 스택의 포즈 · 지난 초점 · 진행 중인 충격을 @p delta 만큼 옮깁니다(월드 원점 이동). */
        void applyWorldOffset( const float3& delta );
        /**
         * @brief 대상이 순간이동했습니다 — 지난 초점과의 차(앞보기 · 머리 흔들림)를 이동으로 읽지 않습니다. 운동을 지운 순간이동(문 · 리스폰)이면 감쇠 · 블렌드도 끊고 새 자리에서 컷으로 시작합니다.
         * @details 고정 시점(`CameraPresetMode::Fixed`)은 카메라가 움직이지 않으므로 컷이 아니다(유니티 시네머신 `OnTargetObjectWarped`, 언리얼 스프링 암의 순간이동 자리).
         */
        void onTargetTeleported( TeleportType type );
        /**
         * @brief 대상이 링크를 넘었습니다 — 대상에 대한 화면 구도를 그대로 둔 채 카메라도 함께 넘깁니다(감쇠가 떠난 자리에서 끌려오지 않는다).
         * @details 대상의 요를 따르는 모드(1인칭 · 3인칭 · 따라가기)와 궤도는 지금 포즈를 옮기고, 궤도는 마우스 요에 링크가 돌린 각을 더한다.
         *          각이 고정된 모드(직교 · 2D · 레일)는 새 자리에서 컷으로 시작하고, 고정 카메라는 움직이지 않는다.
         */
        void onTargetTraversedLink( const SceneLinkTransform& link );
        /** @brief 포즈를 내던 중 컷으로 바꿨으면 true 입니다. 읽으면 지우므로, 카메라에 컷 표시를 넣는 쪽이 한 번만 읽습니다. */
        bool consumeCut();

        /** @brief 출처 하나의 후처리 덧칠입니다. */
        struct PostProcessOverlay
        {
            ComponentHandle     _source{};
            PostProcessSettings _values{};
            float32             _weight{ 0.0f };
        };

    private:
        /** @brief 블렌드 스택의 층 하나입니다. 고정 층은 프리셋을 풀지 않고 `_pose` 를 그대로 냅니다. */
        struct Layer
        {
            CameraPresetDef _def{};
            CameraModeState _state{};
            BlendCurveDef   _blend{};      ///< 아래 층에서 이 층으로 섞는 곡선
            CameraPose      _dampedPose{}; ///< 감쇠를 거친 포즈(손떨림 전)
            CameraPose      _pose{};       ///< 이번 프레임에 이 층이 낸 포즈(손떨림 후). 고정 층은 이것이 출발점이다
            float32         _elapsed{ 0.0f };
            float32         _weight{ 1.0f };
            uint8           _bFrozen{ SW_FALSE }; ///< 프리셋 없이 고정한 포즈
            uint8           _bFresh{ SW_FALSE };  ///< 다음 `step` 이 감쇠 없이 그 위치에서 시작한다
        };

        /** @brief 층 하나를 이번 프레임 포즈로 계산합니다. 모드, 감쇠(새로 켰으면 그 위치 그대로), 손떨림 순으로 처리합니다. 고정 층는 그대로입니다. */
        void evaluateLayer( Layer& inoutLayer, float32 deltaTime, const CameraTarget& target ) const;
        /** @brief 층이 넘치면 가장 아래 둘을 그 둘의 섞인 포즈로 고정해 하나로 합칩니다. */
        void collapseOverflow();
        /** @brief 고정 층 하나를 만듭니다. */
        static Layer makeFrozenLayer( const CameraPose& pose );

    private:
        vector<Layer>                 _listLayer; ///< [0] 이 가장 아래(가장 오래된) 층, 끝이 지금 프리셋
        CameraImpulseListener         _impulseListener;
        CameraFieldOfViewKickListener _fieldOfViewKickListener;
        PROPERTY( Transient )
        vector<PostProcessOverlay>   _listPostProcessOverlay; ///< 섞인 포즈 위에 정한 순서로 섞는 후처리 덧칠(출처마다 하나)
        CameraModeState              _emptyState;             ///< 켠 프리셋이 없을 때 `getModeState` 가 내주는 빈 상태
        CameraPose                   _outputPose;
        CameraUserSettings           _userSettings;
        Duration                     _oneTakeBlend; ///< `setOneTakeBlend` — 컴포넌트가 데이터에서 넣으므로 저장하지 않는다
        const ICameraCollisionProbe* _pProbe;
        uint8                        _bHasPose   : 1;
        uint8                        _bCutQueued : 1;
        [[maybe_unused]] uint8       _reserved   : 6;
    };
} // namespace sw
