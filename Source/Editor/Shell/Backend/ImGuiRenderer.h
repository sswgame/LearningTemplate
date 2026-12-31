/**
 * @file ImGuiRenderer.h
 * @brief 에디터 UI(Dear ImGui)를 RHI 로 그리는 렌더러입니다. 네 백엔드가 같은 코드(셰이더 `editor/shaders/imgui.hlsl`)를 지납니다.
 * @details 언리얼 Slate 가 제 RHI 렌더러(`FSlateRHIRenderer`)로, Godot 가 제 캔버스 렌더러로 UI 를 그리는 자리다. ImGui 의 렌더러 백엔드(`imgui_impl_dx11` …)를 쓰지 않는다 —
 *          그 넷은 백엔드마다 제 스왑체인 · 동기화 · 텍스처 등록을 따로 지어 같은 결함이 사본마다 숨었다(Vulkan 보조 창의 세마포어 재사용). 여기서는
 *          - 그리기: 프레임의 모든 그리기 목록(메인 · 캡처 · 보조 창)을 uint 구조 버퍼 하나에 한 번 올리고(`prepareFrame`), 명령마다 가위 · 루트 상수 · `draw` 를 기록한다(`render`).
 *          - 텍스처: ImGui 텍스처 ID 는 이 렌더러의 칸 번호다. 칸이 RHI 텍스처와 bindless 번호를 든다 — 번호 등록 · 반환은 렌더 스레드가 패스 기록 밖(present 훅)에서 한다
 *            (UI 스레드의 등록이 병렬 패스 기록과 겹치면 bindless 표가 바뀐다 — `requireRegistryMutableNow`). DX11 · GL 은 그 번호를 머티리얼 슬롯 서수로 건다(캔버스와 같다).
 *          - 보조 창: ImGui 플랫폼 창마다 RHI 스왑체인(`IRHISwapChain`)을 하나 두고, 렌더 스레드가 그 백버퍼에 그린다(`renderPlatformWindows`). 표시는 `endFrame` 이 한다.
 *          스레드: 렌더 스레드는 살아 있는 ImGui 상태를 읽지 않는다 — UI 스레드가 다음 UI 프레임을 만드는 동안 그린다(`DrawSnapshotHandoff`). 그리기 목록 · 보조 창은 스냅샷
 *          (`EditorDrawDataSnapshot`)으로, ImGui 동적 텍스처(글꼴 아틀라스)의 생성 · 갱신 · 파괴는 UI 스레드가 픽셀을 복사해 낸 연산(`queueTextureUpdates`)으로 받는다.
 *          보조 창의 크기 변경 · 파괴는 ImGui 가 UI 스레드에서 부르고, 낸 스냅샷이 다 그려진 뒤(`DrawSnapshotHandoff::waitForIdle`) 디바이스가 렌더 스레드와 GPU 를 비우고 한다.
 *          생성은 기다리지 않는다 — 전용 스레드가 짓고(`WindowSwapChainBuilder`) UI 스레드가 다음 프레임들에서 창에 건다(`attachBuiltWindowSwapChains`). 그때까지 창은 비어 있다. 다른 스레드에서
 *          지을 수 없는 백엔드(`RHICapabilities::_bThreadSafeSwapChainCreation` 이 거짓)만 그 자리에서 만든다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/IRenderTargetDeclarationSink.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    class RHIUploadPhase;
} // namespace sw

struct ImDrawData;

namespace sw::editor
{
    class DrawSnapshotHandoff;
    class EditorDrawDataSnapshot;
    class EditorDrawReleaseQueue;

    /**
     * @class ImGuiRenderer
     * @brief ImGui 그리기 목록 · 텍스처 · 보조 창을 RHI 로 다룹니다. `ImGuiEditor` 가 하나를 갖습니다.
     */
    REFLECT( DevReflect )
    class ImGuiRenderer
    {
    public:
        REFLECT_BODY( DevReflect );
        ImGuiRenderer();
        ~ImGuiRenderer();
        ImGuiRenderer( const ImGuiRenderer& )            = delete;
        ImGuiRenderer& operator=( const ImGuiRenderer& ) = delete;

        /**
         * @brief 디바이스에 붙고 PSO(백버퍼 포맷)를 만들며 ImGui 렌더러 칸(`BackendRendererUserData` · 텍스처 · 뷰포트 능력과 창 훅)을 겁니다. 렌더 스레드가 프레임을 기록하기 전에 부릅니다.
         * @param drawHandoff 스냅샷을 렌더 스레드에 넘기는 약속입니다. 보조 창의 스왑체인을 부수거나 바꾸기 전에 낸 스냅샷이 다 그려지기를 기다린다(렌더러보다 오래 산다).
         * @return 셰이더 · PSO 를 만들지 못하면 이유를 남기고 false 입니다(다른 경로로 대신 그리지 않는다).
         */
        [[nodiscard]] bool initialize( IRHIDevice* pRHIDevice, const DrawSnapshotHandoff& drawHandoff );
        /** @brief 보조 창을 부수고, 렌더 스레드와 GPU 를 기다려 미뤄 둔 해제를 끝낸 뒤 텍스처 · 버퍼 · PSO 를 놓습니다. */
        void shutdown();

        /**
         * @brief ImGui 동적 텍스처(글꼴 아틀라스)의 생성 · 갱신 · 파괴 요청을 연산으로 옮겨 담고 ImGui 쪽 상태를 끝냅니다(UI 스레드, `ImGui::Render` 뒤 스냅샷을 내기 전).
         * @details 픽셀은 지금 복사한다 — 다음 UI 프레임이 아틀라스를 키우거나 고치는 동안 렌더 스레드가 같은 버퍼를 읽지 않게. 새 텍스처의 칸 번호(ImGui 텍스처 ID)도 지금 정한다.
         *          그 ID 를 그리는 스냅샷은 이 뒤에 나가므로 렌더 스레드는 연산을 먼저 적용한 뒤 그린다(`prepareFrame`). 파괴는 그 텍스처를 그렸을 수 있는 스냅샷이 다 지나간 뒤에 낸다.
         */
        void queueTextureUpdates();
        /** @brief 다 지은 보조 창 스왑체인을 그 창에 겁니다. 이 프레임의 스냅샷부터 그린다(UI 스레드, `ImGui::UpdatePlatformWindows` 뒤 스냅샷을 내기 전). 기다리지 않습니다. */
        void attachBuiltWindowSwapChains();
        /**
         * @brief 이번 프레임에 그릴 그리기 목록들을 버퍼 하나에 올리고, UI 스레드가 낸 텍스처 연산과 텍스처 칸(bindless 번호)을 처리합니다.
         * @details 렌더 스레드에서, 렌더 패스 밖(`ImGuiEditor::prepareRender`)에서 이 프레임의 `render` 앞에 한 번 부른다 — 열린 패스 안에서 올리면 Vulkan 이 패스를 닫아
         *          그 뒤의 그리기가 버려진다. 버퍼는 프레임에 한 번만 올린다(같은 프레임에 같은 버퍼를 두 번 올리지 않는다 — 캔버스와 같은 규칙). nullptr 항목은 건너뛴다.
         */
        void prepareFrame( const RHIUploadPhase& phase, const vector<ImDrawData*>& listDrawData );
        /**
         * @brief @p drawData 를 지금 열린 렌더 패스에 그립니다. `prepareFrame` 이 이번 프레임에 올린 목록만 그린다(올리지 않은 목록은 오류를 남기고 건너뛴다).
         * @param listExcludedTexture 그리지 않을 텍스처 ID — 에디터 UI 캡처가 개발 겹치기(게임 뷰 위 디버그 HUD)를 빼고 다시 그릴 때 넘긴다(`EditorUICaptureSubsystem::setTextureExcluded`)
         */
        void render( IRHIDevice& device, const ImDrawData& drawData, span<const uint64> listExcludedTexture = {} );
        /**
         * @brief 스냅샷의 보조 창(메인 밖으로 끌어낸 패널)마다 그 창의 스왑체인 백버퍼에 그립니다. 렌더 스레드에서, 메인 그리기 뒤에 부릅니다.
         * @details 열린 패스를 닫고 창마다 패스를 열어 그린 뒤 닫는다. 이번 프레임에 그릴 수 없는 창(`IRHIDevice::prepareSwapChainImage` 가 false)은 건너뛴다.
         */
        void renderPlatformWindows( IRHIDevice& device, EditorDrawDataSnapshot& snapshot );

        /** @brief 보조 창에 그린 누적 횟수입니다(시나리오 감시 값). */
        uint32 getPlatformWindowFrames() const;

        /**
         * @brief RHI 텍스처를 ImGui 텍스처 ID(칸 번호)로 등록합니다. 번호 등록은 다음 `prepareFrame` 이 한다. 핸들이 0 이면 nullptr 입니다.
         * @details UI 스레드(패널 이미지)와 게임 스레드(뷰 렌더 타깃 바꿔 끼우기 — `EditorRenderViewSubsystem::applyReadyAndPublishTargets`)가 부른다. 칸 표는 `_textureMutex` 가 지킨다.
         *          받은 ID 는 게임 → UI 타깃 값 묶음(`EditorRenderViewSubsystem::TargetSnapshot`)으로 UI 에 건너가고, 다음 UI 프레임부터 그린다.
         * @param renderTargetSpace 렌더 타깃이 담은 색 공간(`Texture2D::getRenderTargetColorSpace`, 렌더 타깃이 아니면 `Undeclared`). 형식과 함께 다시 부호화할지 정한다(`Texture2D::isSampledLinear`)
         */
        void* registerTexture( RHITextureHandle texture, RenderTargetColorSpace renderTargetSpace );
        /**
         * @brief `registerTexture` 로 발급한 ID 를 해제합니다. 등록한 스레드(UI · 게임)에서 부릅니다 — 칸 반환은 해제 큐(잠금)가 미룬다.
         * @details 이미 낸 draw 스냅샷이 그 ID 를 그릴 수 있으므로 칸 반환은 `getDrawReleaseQueue()` 에 맡긴다 — 바로 비우면 그 칸을 새 등록이 받아 앞 스냅샷이 다른 텍스처를 그린다.
         *          ID 는 호출한 즉시 무효다(같은 UI 프레임에서 다시 그리지 않는다).
         */
        void unregisterTexture( void* pTextureID );

        /**
         * @brief UI 스레드에서 해제한 리소스(ImGui 텍스처와 그것이 가리키는 RHI 텍스처)의 해제 큐입니다.
         * @details 해제는 그 리소스를 그렸을 수 있는 마지막 프레임의 GPU 작업이 끝난 뒤에 실행된다(`EditorDrawReleaseQueue`). `ImGuiEditor` 가 스냅샷을 낼 때
         *          번호를 알리고, 렌더 스레드가 스냅샷을 그린 프레임에서 디바이스로 넘긴다.
         */
        EditorDrawReleaseQueue& getDrawReleaseQueue();

    private:
        /**
         * @brief 그리기 목록들을 목록마다 정점(uint 다섯) 뒤에 16비트 인덱스(uint 하나에 둘) 차례로 @p pDestination 에 잇습니다. `prepareFrame` 이 목록의 시작 칸을 정할 때와 같은 순회를 지난다.
         * @details `prepareFrame` 이 버퍼의 업로드 메모리에 바로 쓰는 본문이다 — 받는 메모리는 쓰기 결합일 수 있어 읽지 않는다. 홀수 인덱스의 남는 반 칸은 0 이다. nullptr 항목은 건너뛴다.
         * @param pDestination 모든 목록의 칸 수 합(정점 수 × 5 + 올림(인덱스 수 / 2))만큼 쓸 수 있는 자리
         */
        FUNCTION( TestCallable )
        static void writeDrawLists( const vector<ImDrawData*>& listDrawData, uint32* pDestination );

    private:
        struct Impl;
        unique_ptr<Impl> _impl; ///< 칸 표 · 텍스처 연산 · 버퍼 · PSO · 해제 큐 · 보조 창 훅(이 파일만 안다 — 언리얼 `TPimplPtr`)
    };
} // namespace sw::editor
