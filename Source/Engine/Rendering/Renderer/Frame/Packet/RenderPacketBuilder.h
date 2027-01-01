/**
 * @file RenderPacketBuilder.h
 * @brief 게임 스레드가 프레임마다 렌더 스레드에 넘길 패킷(`RenderFramePacket`)을 채웁니다. `Engine` 의 값 멤버입니다.
 * @details 패킷 저장소와 GPU 업로드 큐를 갖고, 채우기는 협력 객체가 나눠 맡습니다: 활성 씬 내용(`RenderPacketSceneCollector`), 주 시점과 추가 뷰(`RenderPacketViewSetup`),
 *          미리보기 씬(`RenderPacketBuilder::ScenePreviews`), 화면 2D(`populateCanvas`). 기동 단계 `FrameRenderer` 가 생성하고 종료합니다.
 *          렌더 스레드는 씬을 보지 못하므로(패킷이 유일한 통로) 씬에서 읽을 것은 모두 여기서 패킷에 담습니다.
 *          부르는 순서(패킷 열기 → 관찰자 → 씬과 뷰 → 캔버스 → 제출)는 `Engine::update` 의 호출 코드에서 볼 수 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/SceneKey.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketSceneCollector.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketViewSetup.h"

namespace sw
{
    struct FrameViewports;
    struct RenderFramePacket;

    class FontSubsystem;
    class FrameRenderer;
    class GPUUploadQueue;
    class IRHIDevice;
    class RenderViewScheduler;
    class RHI;
    class Scene;
    class SceneSubsystem;
    class TaskSubsystem;
    class UISubsystem;

    /**
     * @class RenderPacketBuilder
     * @brief 프레임 패킷을 채우는 게임 스레드 쪽 지휘자입니다. 패킷 저장소 · 업로드 큐의 수명과 채우기 순서를 갖고, 내용은 협력 객체가 싣습니다.
     * @details 패킷과 업로드 큐는 힙에 둡니다. 값으로 들면 이 헤더가 Graphics 의 씬 스냅샷 헤더들을 App 까지 끌고 갑니다(전방 선언으로 끊습니다).
     *          헤드리스 작업에는 기동 단계가 서지 않아 아무것도 없습니다(`isInitialized` 가 false).
     */
    class SW_API RenderPacketBuilder
    {
    public:
        RenderPacketBuilder();
        ~RenderPacketBuilder();

        RenderPacketBuilder( const RenderPacketBuilder& )            = delete;
        RenderPacketBuilder& operator=( const RenderPacketBuilder& ) = delete;

        /**
         * @brief 없는 객체를 만들고, 디바이스에 매인 설정(배치 합치기, 업로드 큐의 디바이스)을 @p device 로 설정합니다.
         * @details 백엔드 교체로 다시 시작할 때는 있는 객체를 그대로 쓰고 디바이스에 매인 설정만 새로 설정합니다.
         */
        void initialize( IRHIDevice& device, TaskSubsystem* pTaskManager );
        /** @brief 씬 스냅샷 빌더가 보관한 머티리얼과 인스턴스를 놓습니다. 디바이스가 살아 있을 때 부릅니다(렌더러 종료와 같은 시점). */
        void shutdown();
        /** @brief 객체를 모두 없앱니다. 기동이 어디서 멈췄든 불리므로 null 안전합니다. */
        void destroy();

        /** @brief 패킷을 낼 수 있는지(기동 단계 `FrameRenderer` 가 섰는지) 반환합니다. */
        bool isInitialized() const;
        /** @brief 주 시점 · 자동 렌더 배율 · 추가 뷰 일정입니다. 감시 값(`RenderView.HiddenCount` 등) · 개발 도구의 고정 값 · 뷰 대상을 버릴 때의 일정 재시작이 여기로 간다. */
        RenderPacketViewSetup& getViewSetup() { return _views; }
        /** @brief 씬 스냅샷 빌더가 머티리얼이 달라도 배치를 합치는지 반환합니다(없으면 false). 백엔드 교체 뒤 로그가 읽습니다. */
        bool shouldMergeBatchesAcrossMaterials() const;

        /** @brief 링에서 돌아온 저장소를 이번 프레임용으로 비우고 유효로 표시해 돌려줍니다. `isInitialized` 일 때만 부릅니다. */
        RenderFramePacket& beginPacket();
        /**
         * @brief 주 출력, 주 광원, 라이트, 카메라, 그림자, 추가 뷰, 애니메이션 LOD 뷰를 싣고 씬 스냅샷을 내보냅니다(GPU 업로드 요청 포함).
         * @param pActiveScene 활성 씬입니다. null 이면 주 출력만 싣습니다.
         * @param sceneViewCameraProvider 씬 뷰 카메라 조회입니다. 씬 뷰가 있을 때만, 씬 틱과 기본 카메라 보장 뒤에 부릅니다.
         * @param renderDeltaTime 실제 경과입니다 — 추가 뷰 갱신 주기의 시계(`IEngineRenderer::submitFrame`).
         * @param rhi 주 출력 크기가 0 일 때(백버퍼 경로) 스왑체인 크기를 읽습니다.
         */
        void populateScene( RenderFramePacket& packet, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, Scene* pActiveScene,
                            RealSeconds renderDeltaTime, const RHI& rhi, const FrameRenderer* pFrameRenderer );
        /**
         * @brief 패킷 없이 끝난 게임 걸음(배속 프레임의 앞 걸음) 뒤에 LOD 가 볼 게임 화면의 뷰를 지금 카메라로 바꿉니다(게임 스레드, 틱 밖).
         * @details LOD 는 지난 패킷의 뷰로 갱신 주기를 고르고, 주기는 포즈를 지나 히트박스 · 래그돌에 닿는다. 걸음마다 바꾸지 않으면 같은 게임 시간이 한 프레임에 묶인 걸음 수에 따라 다른 결과를 낸다.
         *          호스트가 정하는 뷰(CCTV · 거울, `LODView::_bHostDriven`)는 지난 패킷의 것을 둔다.
         */
        void advanceLODViews( Scene& activeScene );
        /**
         * @brief 화면 2D(런타임 UI 의 캔버스, 월드 UI 캔버스, 개발 테스트 이미지), 글리프 아틀라스 구간, 색각 보정을 싣습니다(게임 스레드 — 언리얼 `FSlateApplication` 이 그린 요소 목록을 `FSlateRHIRenderer` 로 넘기는 자리).
         * @param bSceneMain 씬 뷰가 주 출력인 프레임이면 화면 UI 를 싣지 않습니다. UI 는 게임 화면(게임 뷰, 백버퍼)에만 있습니다.
         */
        void populateCanvas( RenderFramePacket& packet, bool bSceneMain, UISubsystem* pUISystem, FontSubsystem* pFontSubsystem, const RHI* pRHI );
        /**
         * @brief 패킷의 GPU 투영 마커(`CanvasFrameData::_listMarker`) 중 활성 씬의 메시에 붙은 것에 GPUScene 인스턴스 칸을 풉니다(`populateScene` · `populateCanvas` 뒤).
         * @details 마커가 속한 관리자가 활성 씬의 것이 아니거나 칸을 못 찾으면 기록은 월드 점을 쓴다(`_instanceSlot` 이 비어 있다).
         */
        void resolveMarkerInstanceSlots( RenderFramePacket& packet, const UISubsystem* pUISystem, const Scene* pActiveScene ) const;
        /**
         * @brief 호스트가 요청한 미리보기 씬 뷰(`FrameViewports::_arrPreviewView`)를 예산 안에서 골라 미리보기 패킷을 하나씩 채워 @p packet 에 붙입니다(`ScenePreviews::populate`).
         * @details 씬마다 스냅샷 빌더를 따로 둔다(빌더의 재구축 판단 캐시가 씬별이기 때문이다). 요청이 끊긴 씬의 빌더는 이 프레임에 해제한다.
         *          미리보기 패킷에는 주 광원, 라이트, 그림자, 카메라, 씬 스냅샷만 싣는다. 추가 뷰, 캔버스, 스크린샷은 주 패킷에만 있다.
         * @param sceneManager 씬 키로 씬을 찾는 곳입니다(`SceneSubsystem::findPreviewScene`). 없는 키는 건너뜁니다.
         * @param renderDeltaTime 실제 경과입니다 — 미리보기 갱신 상한(`RenderSettings::_maxPreviewUpdateRate`)의 시계.
         */
        void populateScenePreviews( RenderFramePacket& packet, const FrameViewports& views, const SceneSubsystem& sceneManager, RealSeconds renderDeltaTime );

    private:
        /**
         * @class ScenePreviews
         * @brief 미리보기 씬마다의 GT 쪽 스냅샷 빌더와 미리보기 패킷 채우기입니다. 요청이 끊긴 씬의 빌더는 그 프레임에 해제합니다.
         * @details `RenderPacketBuilder` 가 값으로 소유합니다. 씬마다 씬 채우기(`RenderPacketSceneCollector`, 주 화면과 같은 객체)를 따로 둔다(스냅샷 빌더의 재구축 판단 캐시가 씬별이다) —
         *          언리얼 에디터 미리보기 씬(`FPreviewScene`)이 자기 `FScene` 을 갖는 것과 같다.
         */
        class SW_API ScenePreviews
        {
        public:
            ScenePreviews();
            ~ScenePreviews();

            ScenePreviews( const ScenePreviews& )            = delete;
            ScenePreviews& operator=( const ScenePreviews& ) = delete;

            /** @brief 씬 채우기를 만들 디바이스를 정합니다(배치 합치기 등 디바이스에 매인 설정 — 주 화면과 같은 규칙). 있는 채우기도 다시 맞춘다. */
            void initialize( IRHIDevice& device );
            /** @brief 씬 채우기를 모두 내립니다 — 머티리얼 · 인스턴스 소유를 놓으므로 디바이스가 살아 있을 때 부릅니다. */
            void clear();

            /**
             * @brief 호스트가 요청한 미리보기 씬 뷰(`FrameViewports::_arrPreviewView`)를 예산 안에서 골라 미리보기 패킷을 하나씩 채워 @p packet 에 붙입니다.
             * @details 미리보기 패킷에는 씬 하나의 채우기(`RenderPacketSceneCollector::fillSceneView` — 주 광원, 라이트, 그림자, 카메라, 씬 스냅샷)만 싣는다. 추가 뷰, 캔버스, 스크린샷은 주 패킷에만 있다.
             *          한 프레임에 그리는 수는 `RenderSettings::_maxPreviewViewsPerFrame` 까지고, 넘치면 가장 오래 기다린 뷰부터 돌아가며 채운다. 뷰마다 1 초에 `RenderSettings::_maxPreviewUpdateRate` 번까지만 그린다. 미룬 뷰의 타깃은 지난 그림을 그대로 든다.
             *          사라진 씬(매니저가 더는 찾지 못한다)의 채우기는 내리고 그 키를 `RenderFramePacketDeltas::_listRetiredSceneKey` 에 싣는다 — 요청만 끊긴 씬(창을 가렸다)은 남긴다.
             * @param sceneManager 씬 키로 씬을 찾는 곳입니다(`SceneSubsystem::findPreviewScene`). 없는 키는 건너뜁니다.
             * @param renderDeltaTime 실제 경과입니다. 그리지 않는 패킷도 시계에는 든다.
             * @param pUploadQueue GPU 업로드 요청을 받을 큐입니다(없으면 요청하지 않는다).
             */
            void populate( RenderFramePacket& packet, const FrameViewports& views, const SceneSubsystem& sceneManager, RealSeconds renderDeltaTime, GPUUploadQueue* pUploadQueue );

        private:
            /** @brief 미리보기 씬 하나의 채우기입니다. 씬 키로 찾습니다. */
            struct ScenePreviewEntry
            {
                unique_ptr<RenderPacketSceneCollector> _collector;
                SceneKey                               _sceneKey{};
            };
            /** @brief 씬 키의 항목을 찾고, 없으면 만듭니다. */
            ScenePreviewEntry& getOrCreateEntry( SceneKey sceneKey );

        private:
            /** @brief 미리보기 씬마다의 채우기입니다. 요청이 끊긴 씬의 것은 해제합니다. */
            vector<ScenePreviewEntry> _listEntry;
            /** @brief 예산을 넘는 미리보기 뷰를 돌아가며 고릅니다(추가 뷰와 같은 규칙). */
            unique_ptr<RenderViewScheduler> _viewScheduler;
            /** @brief 새 채우기를 맞출 디바이스입니다(`initialize`). 없으면 미리보기를 채우지 않는다. */
            IRHIDevice* _pDevice;
            /** @brief `_viewScheduler` 의 시각(초)입니다. 실제 경과(`populate` 의 renderDeltaTime)의 누적입니다. */
            float64 _viewClock;
        };

        /**
         * @brief GT 가 프레임마다 채우는 패킷입니다. 링의 슬롯과 바꿔 가며 돕니다(`RenderThread::submit`).
         * @details 링에서 돌아온 저장소를 그대로 다시 채웁니다(지역 변수로 두면 스냅샷의 배치와 그룹 목록, 라이트 목록이
         *          프레임마다 새로 할당됩니다).
         */
        unique_ptr<RenderFramePacket> _packetScratch;
        /** @brief 주 씬과 미리보기 씬의 GPU 업로드 요청을 받는 큐입니다(스냅샷을 내보내기 전에 비운다). */
        unique_ptr<GPUUploadQueue> _gpuUploadQueue;
        RenderPacketSceneCollector _scene;              ///< 활성 씬의 스냅샷 빌더와 라이트 · 그림자 · LOD 뷰 채우기
        RenderPacketViewSetup      _views;              ///< 주 시점 카메라 · 자동 렌더 배율 · 추가 뷰 일정
        ScenePreviews              _previews;           ///< 미리보기 씬마다의 스냅샷 빌더
        vector<LODView>            _listSteppedLODView; ///< `advanceLODViews` 가 짓는 뷰 목록(재사용)
    };
} // namespace sw
