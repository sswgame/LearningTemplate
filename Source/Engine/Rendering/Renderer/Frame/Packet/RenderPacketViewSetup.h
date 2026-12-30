/**
 * @file RenderPacketViewSetup.h
 * @brief 패킷의 시점을 정합니다(게임 스레드). 주 시점 카메라 고르기, 자동 렌더 배율, 보기 모드, 추가 뷰(CCTV · 화면 사각형 · 씬 뷰) 고르기입니다.
 * @details `RenderPacketBuilder` 가 값으로 소유합니다. 언리얼 `FSceneViewFamily` 를 만드는 자리(`FSceneView` 설정과 씬 캡처 뷰 일정)에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RenderViewSettings;
    struct FrameViewports;
    struct RenderFramePacket;
    struct RenderViewRequest;

    class CameraComponent;
    class FrameRenderer;
    class DynamicResolutionController;
    class RealtimeReflectionCapture;
    class RenderViewScheduler;
    class Scene;

    enum class ThermalStatus : uint8;

    /**
     * @class RenderPacketViewSetup
     * @brief 패킷의 주 시점과 추가 뷰를 정하는 게임 스레드 쪽 상태(추가 뷰 스케줄러 · 그 시계 · 자동 렌더 배율 조정기)입니다.
     */
    REFLECT( DevReflect )
    class SW_API RenderPacketViewSetup
    {
    public:
        /** @brief `RenderPacketViewSetup::populateMainView` 가 고른 이번 프레임의 시점입니다. 추가 뷰 고르기와 씬 내용 채우기가 읽습니다. */
        struct MainView
        {
            CameraComponent* _pCamera{ nullptr };          ///< 주 시점 카메라(없으면 주 시점 없는 프레임 — 렌더러가 그리지 않는다)
            CameraComponent* _pSceneViewCamera{ nullptr }; ///< 씬 뷰 카메라(씬 뷰가 없거나 꺼졌으면 nullptr)
            uint32           _outputWidth{ 0 };            ///< 주 출력 크기(게임 뷰 RT 면 그 크기, 백버퍼 경로면 스왑체인 크기)
            uint32           _outputHeight{ 0 };
            float32          _autoRenderScale{ 1.0f }; ///< 주 시점 · 화면 사각형 뷰에 곱할 자동 렌더 배율
            RenderViewMode   _sceneViewMode{};         ///< 씬 뷰 툴바의 보기 모드
            bool             _bCameraCut{ false };     ///< 주 시점 카메라가 컷했거나 바뀌었다(원점 이동만은 아니다 — 시점과 대상의 거리가 그대로다)
        };

        REFLECT_BODY( DevReflect );
        RenderPacketViewSetup();
        ~RenderPacketViewSetup();

        RenderPacketViewSetup( const RenderPacketViewSetup& )            = delete;
        RenderPacketViewSetup& operator=( const RenderPacketViewSetup& ) = delete;

        /** @brief 추가 뷰 스케줄러가 없으면 만듭니다(백엔드 교체로 다시 시작할 때는 있는 것을 그대로 씁니다). */
        void initialize();
        /** @brief 추가 뷰 스케줄러를 없앱니다. */
        void destroy();

        /**
         * @brief 주 시점 카메라를 고르고(씬 뷰가 주 출력이면 씬 뷰 카메라, 아니면 게임 카메라) 주 시점 설정 · 뷰-투영 · 보기 모드를 @p packet 에 싣습니다.
         * @details 쓸 카메라가 없으면 한 번 오류로 알립니다(기본 카메라로 대신 그리지 않는다). 자동 렌더 배율은 카메라와 상관없이 프레임마다 한 번 렌더러의 GPU 프레임 표본으로 갱신합니다.
         * @param sceneViewCameraProvider 씬 뷰 카메라 조회입니다. 씬 뷰가 있을 때만, 씬 틱과 기본 카메라 보장 뒤에 부릅니다.
         * @details 주 출력 크기는 패킷에 이미 풀려 있다(`RenderPacketBuilder::populateScene` 이 백버퍼 크기까지 푼다).
         */
        MainView populateMainView( RenderFramePacket& packet, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, Scene& activeScene,
                                   const FrameRenderer* pFrameRenderer );
        /**
         * @brief 추가 뷰(캡처 카메라 · 화면 사각형) 중 이번 프레임에 그릴 것을 갱신 주기 · 보이는가 · 예산으로 고르고(쉬는 뷰도 실린다), 씬 뷰를 주 출력 여부에 맞춰 넣거나 뺍니다.
         * @details 주 시점 그림자가 정해진 뒤에 부릅니다(추가 뷰의 그림자는 그 뒤 `RenderPacketSceneCollector::populateViewShadows`).
         * @return 이번 프레임에 그리는 추가 뷰(분할 화면 · CCTV) 가운데 카메라가 컷한 것이 있으면 true 입니다(원점 이동만으로 표시한 컷은 세지 않는다).
         * @param renderDeltaTime 실제 경과입니다. 갱신 주기는 실제 시간으로 센다 — 게임 시간이 서도(정지 · 사진 앞 렌더 정착) 버린 뷰를 다시 그린다.
         */
        [[nodiscard]] bool collectExtraViews( RenderFramePacket& packet, const FrameViewports& views, Scene& activeScene, const MainView& mainView, RealSeconds renderDeltaTime,
                                              const FrameRenderer* pFrameRenderer );
        /**
         * @brief 추가 뷰 갱신 주기를 처음부터 셉니다 — 다음 수집에서 모든 뷰가 "한 번도 안 그림" 으로 먼저 그려진다.
         * @details 렌더러가 뷰 대상을 버리는 때(`EngineRenderer::resetViewTargets` — 사진 앞 렌더 정착) 부른다. 남기면 버린 뷰를 다시 그리는 프레임이 앞 단계에서 흐른 시간에 따라 갈린다.
         */
        void restartViewSchedule();
        /** @brief 마지막 `collectExtraViews` 에서 보임 판정으로 쉰 추가 뷰 수입니다. 진단 읽기입니다(감시 값 `RenderView.HiddenCount` — 게임 스레드). */
        uint32 getLastHiddenViewCount() const { return _lastHiddenViewCount; }
        /** @brief 마지막 프레임 주 시점에 곱한 자동 렌더 배율입니다(감시 값 `Render.AutoRenderScale` — 게임 스레드). */
        float32 getLastDynamicResolutionScale() const { return _lastAutoRenderScale; }
        /**
         * @brief 자동 렌더 배율을 @p scale(0 초과 1 이하)로 고정합니다. 0 이면 풉니다(조정기 경로로 돌아간다).
         * @details 개발 도구(`-gv_autoRenderScaleForce`, Shipping 에 없다)만 부르는 창구다 — 런타임은 개발 변수를 읽지 않는다(`MeshLODSubsystem::setForcedLOD` 와 같은 모양).
         */
        void setForcedDynamicResolutionScale( float32 scale ) { _forcedAutoRenderScale = scale; }
        /**
         * @brief 자동 렌더 배율이 볼 열 상태를 @p status 로 고정합니다. `ThermalStatus::Unknown` 이면 풉니다(플랫폼 질의로 돌아간다).
         * @details 개발 도구(`-gv_thermalStatusForce`, Shipping 에 없다)만 부르는 창구다. 열 상태를 알려 주지 않는 데스크톱에서 열 반응을 시험한다.
         */
        void setForcedThermalStatus( ThermalStatus status ) { _forcedThermalStatus = status; }
        /** @brief 마지막 `collectExtraViews` 에서 자리(`RenderSettings::_maxExtraViewCount`)를 얻지 못한 추가 뷰 수입니다(감시 값 `RenderView.OverflowCount` — 게임 스레드). */
        uint32 getLastOverflowViewCount() const { return _lastOverflowViewCount; }
        /** @brief 마지막 `collectExtraViews` 에서 갱신 주기 · 예산(`gv_renderViewBudget` · `gv_renderViewMegapixelBudget`)까지 지나 그린 추가 뷰 수입니다(감시 값 `RenderView.DrawnCount` — 게임 스레드). */
        uint32 getLastDrawnViewCount() const { return _lastDrawnViewCount; }
        /** @brief 실시간 반사 프로브의 데이터를 갈아 끼운 누계입니다(감시 값 `Render.RealtimeReflectionUpdates` — 게임 스레드). */
        uint32 getRealtimeReflectionUpdateCount() const;

    private:
        /**
         * @class PostProcessMaterialManager
         * @brief 블렌더블이 가리키는 머티리얼의 참조(`MaterialCache::Handle`)를 프레임을 넘어 쥐고, 읽기를 마친(Ready) 것의 렌더 사본을 뷰에 싣습니다.
         * @details `RenderPacketViewSetup` 이 값으로 소유한다. 뷰마다 `resolve`, 프레임 끝에 `endFrame` 이 이번 프레임에 쓰이지 않은 참조를 놓는다(볼륨을 나가면 머티리얼도 놓인다).
         *          PostProcess 영역이 아닌 머티리얼(`kMaterialDomainPostProcessDefine` 없음)은 오류를 한 번 남기고 싣지 않는다 — 메시용 셰이더로 풀스크린을 그리지 않는다.
         *          언리얼은 블렌더블이 UMaterialInterface 를 직접 쥐지만, 여기서는 값(경로)을 들고 이 자리가 참조를 센다(볼륨 값이 데이터라 복사가 싸다).
         */
        class SW_API PostProcessMaterialManager
        {
        public:
            PostProcessMaterialManager();
            PostProcessMaterialManager( const PostProcessMaterialManager& )            = delete;
            PostProcessMaterialManager& operator=( const PostProcessMaterialManager& ) = delete;

            /** @brief @p inoutSettings 의 블렌더블(`_postProcess._listBlendable`)을 차례대로 풀어 `_listPostProcessMaterial` 을 채웁니다(지우고 채운다). 읽는 중인 머티리얼은 다음 프레임에 실린다. */
            void resolve( RenderViewSettings& inoutSettings );
            /** @brief 이번 프레임에 어느 뷰도 쓰지 않은 머티리얼 참조를 놓고 프레임 번호를 넘깁니다. 모든 뷰의 `resolve` 뒤에 부릅니다. */
            void endFrame();
            /** @brief 쥔 참조를 모두 놓습니다(엔진 서비스가 내려가기 전). */
            void releaseAll() { _listEntry.clear(); }

        private:
            /** @brief 참조를 쥔 머티리얼 하나입니다. */
            struct Entry
            {
                hashed_string         _path;
                MaterialCache::Handle _material{}; ///< 늘 쥐고 있다(빌리지 못하면 항목을 만들지 않는다)
                uint64                _lastUsedFrame{ 0 };
                uint8                 _bDomainReported{ SW_FALSE }; ///< PostProcess 영역이 아니라는 오류를 이미 남겼다
            };

            /** @brief @p path 의 항목을 찾거나 참조를 확보해 만듭니다. 확보하지 못하면 nullptr 입니다. */
            Entry* getOrCreateEntry( const hashed_string& path );

        private:
            vector<Entry> _listEntry;
            uint64        _frame;
        };

        /**
         * @brief 자동 렌더 배율(`gv_autoRenderScale`)에 렌더러의 GPU 프레임 표본(`GPUFrameTimer`)을 넣고 주 시점 배율에 곱할 값을 돌려줍니다. 꺼져 있으면 1 입니다.
         * @details 장치에 타임스탬프가 없으면 오류를 한 번 남기고 끕니다(벽시계로 대신하지 않는다).
         */
        float32 updateDynamicResolution( const FrameRenderer* pFrameRenderer );
        /** @brief 조정기 경로(`gv_autoRenderScale`)의 배율입니다. 고정 값(`setForcedDynamicResolutionScale`)이 없을 때 `updateDynamicResolution` 이 부른다. */
        float32 updateDynamicResolutionScale( const FrameRenderer* pFrameRenderer );
        /** @brief 조정기에 넣을 열 상태입니다. 고정 값이 있으면 그것, 아니면 `kThermalQueryFrameInterval` 프레임마다 플랫폼에 묻고 그 사이는 지난 답입니다. */
        ThermalStatus pollThermalStatus();
        /** @brief 켠 실시간 반사 프로브가 있으면 이번 프레임에 찍을 면을 @p outRequest 에 채우고 true 입니다. */
        bool updateReflectionCapture( Scene& activeScene, const FrameRenderer* pFrameRenderer, RenderViewRequest& outRequest );
        /**
         * @brief 주 시점과 추가 뷰의 후처리 블렌더블을 머티리얼로 풀어 뷰 설정에 싣고(`PostProcessMaterialManager`), 이번 프레임에 쓰이지 않은 머티리얼 참조를 놓습니다.
         * @details 뷰 고르기(`populateMainView` · `collectExtraViews`)가 끝난 뒤에 부릅니다 — 블렌더블은 뷰 설정을 만들 때 볼륨을 섞은 값이다.
         */
        void resolvePostProcessMaterials( RenderFramePacket& packet );
        /**
         * @brief 지난 프레임과 화면이 이어지지 않는 주 시점인지(컷) 답합니다 — 카메라가 바뀌었거나 월드 원점이 옮겨졌습니다.
         * @details 컷 표시(`CameraComponent::markCut`)는 한 카메라 안의 끊김이다. 다른 카메라로 바뀌는 길(시퀀서 컷 · 우선순위 · 씬 전환 · 씬 뷰 ↔ 게임 뷰)은 아무도 표시하지 않아
         *          앞 카메라의 TAA · 깊이 기록을 이었고, 원점 이동은 지난 뷰-투영(옛 원점)으로 새 좌표를 되짚어 카메라 재투영과 가림 판정이 어긋났다.
         *          언리얼은 뷰 타깃 전환이 `bCameraCut` 을 세우고 원점 이동이 지난 뷰 행렬을 옮긴다(여기서는 한 프레임 버린다 — 드물고 한 길이다).
         */
        FUNCTION( TestCallable )
        static bool isMainViewCut( uint64 previousCameraID, uint64 cameraID, const double3& previousOrigin, const double3& origin );
        /**
         * @brief 카메라 뷰(캡처 카메라 · 화면 사각형 · 씬 뷰)가 쓸 수 있는 자리 수입니다. 실시간 반사를 찍는 뷰가 있으면 한 자리를 남깁니다.
         * @details 찍는 뷰는 맨 뒤에 실려, 자리를 남기지 않으면 카메라 뷰가 다 찬 장면에서 반사가 한 번도 갱신되지 않는다. 자리가 하나뿐이면 카메라 뷰가 갖는다.
         */
        FUNCTION( TestCallable )
        static uint32 computeMaxCameraViewCount( uint32 maxExtraViewCount, bool bCaptureView );

    private:
        /** @brief 열 상태를 묻는 프레임 간격입니다. 질의가 바인더 IPC(Android)이고 피부 온도 센서는 초 단위로 바뀌어 60 Hz 에서 1 초쯤이면 된다. */
        static constexpr uint32 kThermalQueryFrameInterval = 60;

    private:
        /** @brief 추가 뷰(CCTV, 백미러, PiP) 중 이번 프레임에 그릴 것을 고르는 스케줄러(갱신 주기, 예산)입니다. */
        unique_ptr<RenderViewScheduler> _renderViewScheduler;
        /** @brief 실시간 반사 프로브를 찍는 뷰입니다. 갱신 주기 · 예산은 보지 않습니다(늘 한 면이다). */
        unique_ptr<RealtimeReflectionCapture> _reflectionCapture;
        /** @brief 스케줄러의 시각(초)입니다. 실제 경과(`collectExtraViews` 의 renderDeltaTime)의 누적입니다. */
        float64 _renderViewClock;
        /** @brief 마지막 수집에서 보임 판정으로 쉰 추가 뷰 수입니다(`getLastHiddenViewCount`). */
        uint32 _lastHiddenViewCount;
        uint32 _lastOverflowViewCount; ///< 마지막 수집에서 자리를 얻지 못한 추가 뷰 수(`getLastOverflowViewCount`)
        uint32 _lastDrawnViewCount;    ///< 마지막 수집에서 그린 추가 뷰 수(`getLastDrawnViewCount`)
        /** @brief 뷰의 후처리 블렌더블이 가리키는 머티리얼의 참조와 렌더 사본입니다(`resolvePostProcessMaterials`). */
        PostProcessMaterialManager _postProcessMaterials;
        /** @brief 주 시점 자동 렌더 배율 조정기입니다(`gv_autoRenderScale`). 처음 켤 때 만듭니다. */
        unique_ptr<DynamicResolutionController> _dynamicResolutionController;
        /** @brief 마지막 프레임의 자동 렌더 배율입니다(`getLastDynamicResolutionScale`). */
        float32 _lastAutoRenderScale;
        /** @brief 개발 도구가 건 고정 배율입니다(0 = 없음, `setForcedDynamicResolutionScale`). */
        float32 _forcedAutoRenderScale;
        /** @brief 개발 도구가 건 열 상태입니다(Unknown = 없음, `setForcedThermalStatus`). */
        ThermalStatus _forcedThermalStatus;
        /** @brief 마지막으로 플랫폼에 물은 열 상태입니다(`pollThermalStatus`). */
        ThermalStatus _thermalStatus;
        uint8         _bAutoRenderScaleActive : 1;
        /** @brief 활성 씬에 쓸 카메라가 없다는 오류를 이미 알렸는지입니다. 카메라가 생기면 다시 알릴 수 있게 내립니다. */
        uint8 _bMissingCameraReported : 1;
        uint8 _bOriginShifted         : 1; ///< 이번 프레임에 월드 원점이 옮겨졌다(추가 뷰도 컷이다)
        /** @brief 다음 열 상태 질의까지 남은 프레임입니다(0 이면 이번 프레임에 묻는다). */
        uint32 _thermalQueryCountdown;
        /** @brief 지난 프레임 주 시점 카메라입니다(0 = 없음). 컴포넌트 번호는 같은 엔진의 씬끼리 겹치지 않아 씬 전환도 다른 번호다. */
        uint64 _lastMainCameraID;
        /** @brief 지난 프레임 활성 씬의 월드 원점입니다. */
        double3 _lastWorldOrigin;
    };
} // namespace sw
