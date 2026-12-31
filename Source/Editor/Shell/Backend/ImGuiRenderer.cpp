#include "pch.h"

#include "Editor/Shell/Backend/ImGuiRenderer.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Backend/EditorDrawDataSnapshot.h"
#include "Editor/Shell/Backend/IImGuiPlatformBackend.h"
#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"
#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"
#include "Editor/Shell/Backend/Model/WindowSwapChainCloser.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct ImGuiRendererInternal
        {
            static constexpr uint32 kOpaqueChannel = 255u; ///< 알파만 든 글꼴 아틀라스를 흰 RGBA 로 편다

            /** @brief 셰이더 — 에디터 전용이라 에디터 도메인에 둔다. 정점 배치가 아래 static_assert 와 묶여 있어 데이터로 바꿔 끼우지 않는다. */
            static constexpr const utf8* kShaderPath = "editor/shaders/imgui.hlsl";
            /** @brief ImDrawVert 하나가 차지하는 uint 칸 수입니다(셰이더 `kImGuiVertexWords`). */
            static constexpr uint32 kVertexWords = 5u;
            /** @brief 루트 상수입니다. 셰이더 `SW_ROOT_CONSTANTS_BEGIN` 블록의 배치를 그대로 옮긴다. */
            struct RootConstants
            {
                uint32  _vertexBase;
                uint32  _indexBase;
                uint32  _texture;
                float32 _scaleX;
                float32 _scaleY;
                float32 _offsetX;
                float32 _offsetY;
                uint32  _linearTexel;  ///< 1 이면 샘플이 선형이라 셰이더가 다시 부호화한다(`Texture2D::isSampledLinear`)
                uint32  _quarterTurns; ///< 열린 패스가 미리 돌린 스왑체인 이미지면 시계 방향 90 도 회전 수(`RHISurfaceRotation::getQuarterTurns`), 텍스처 · 보조 창은 0
            };
            /**
             * @brief `ImTextureStatus_WantDestroy` 텍스처를 파괴하기 전에 기다릴 ImGui 프레임 수입니다.
             * @details 렌더 스레드가 그리는 스냅샷(최대 `kMaxFrameCountInFlight` 장)이 옛 아틀라스를 아직 그릴 수 있다. 파괴 연산은 그 뒤에 내고, GPU 사용은 백엔드의 해제(번호 · 텍스처)가 기다린다.
             */
            static constexpr int32 kTextureDestroyDelayFrames = static_cast<int32>( constant::render::kMaxFrameCountInFlight + 1u );

            static_assert( sizeof( ImDrawVert ) == kVertexWords * sizeof( uint32 ), "ImDrawVert must be pos float2 + uv float2 + col uint (imgui.hlsl)" );
            static_assert( sizeof( ImDrawIdx ) == 2u, "imgui.hlsl reads 16-bit indices, two per uint" );
            static_assert( sizeof( RootConstants ) == shaderslot::GPUStructSize::findBytes( kShaderPath, shaderslot::cbname::kRootConstants ),
                           "imgui.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kArrGPUStructSize)" );

            /** @brief ImGui 텍스처 ID ↔ 칸 번호(0 은 ImGui 의 무효 ID 라 하나를 더한다). */
            static ImTextureID makeTextureID( uint32 slotIndex ) { return static_cast<ImTextureID>( slotIndex ) + 1u; }
            static bool        tryGetSlotIndex( uint64 textureID, uint32& outSlotIndex )
            {
                if ( textureID == 0u )
                    return false;
                outSlotIndex = static_cast<uint32>( textureID - 1u );
                return true;
            }

            /** @brief UI PSO 의 서술입니다. 곧은 알파(ImGui 의 규약 — 글꼴 아틀라스 · 색 모두 곱하지 않은 알파다), 깊이 · 컬링 없음. 캡처 텍스처와 보조 창도 이 포맷이라 PSO 는 하나다. */
            static RHIPipelineStateDesc makePSODesc( RHIFormat format )
            {
                RHIPipelineStateDesc desc = RHIPipelineStateDesc::makeFullScreen( kShaderPath, format, 1 );
                desc._renderState.setAllBlendTargets( BlendTargetState::makeStraightAlpha() );
                return desc;
            }

            static ImGuiRenderer* findRenderer() { return ImGui::GetCurrentContext() != nullptr ? static_cast<ImGuiRenderer*>( ImGui::GetIO().BackendRendererUserData ) : nullptr; }

            /**
             * @brief 감시 값 `Editor.PlatformWindows` — 스왑체인을 단 보조 창(메인 밖의 OS 창) 가운데 패널 창을 띄운 것의 수입니다. 렌더러가 없으면 값이 없습니다.
             * @details 툴팁 · 팝업도 메인 창 가장자리에서는 제 OS 창이 된다(가상 커서가 가장자리 근처면) — 패널을 띄우고 닫는 시나리오가 그것까지 세지 않게 뺀다.
             */
            [[nodiscard]] static bool tryGetPlatformWindows( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                if ( findRenderer() == nullptr )
                    return false;
                uint32 count{ 0 };
                for ( int32 index = 1; index < ImGui::GetPlatformIO().Viewports.Size; ++index )
                {
                    const ImGuiViewportP* const pViewport    = static_cast<const ImGuiViewportP*>( ImGui::GetPlatformIO().Viewports[index] );
                    const bool                  bPanelWindow = pViewport->RendererUserData != nullptr && pViewport->Window != nullptr &&
                                                               ( pViewport->Window->Flags & ( ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Popup ) ) == 0;
                    count += bPanelWindow ? 1u : 0u;
                }
                outValue = static_cast<float64>( count );
                return true;
            }
            /** @brief 감시 값 `Editor.PlatformWindowFrames` — 보조 창에 그린 누적 횟수입니다. */
            [[nodiscard]] static bool tryGetPlatformWindowFrames( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ImGuiRenderer* const pRenderer = findRenderer();
                if ( pRenderer == nullptr )
                    return false;
                outValue = static_cast<float64>( pRenderer->getPlatformWindowFrames() );
                return true;
            }

            /** @brief @p texture 의 (@p x, @p y) 부터 @p width × @p height 구간을 RGBA8 로 복사합니다. Alpha8 이면 흰색 + 알파로 넓힌다 — 셰이더는 RGBA 하나만 읽는다. */
            static void copyRegion( ImTextureData& texture, uint32 x, uint32 y, uint32 width, uint32 height, vector<uint8>& outBytes )
            {
                outBytes.resize( static_cast<size_t>( width ) * height * 4u );
                for ( uint32 row = 0; row < height; ++row )
                {
                    const uint8* pSource = static_cast<const uint8*>( texture.GetPixelsAt( static_cast<int32>( x ), static_cast<int32>( y + row ) ) );
                    uint8*       pTarget = outBytes.data() + static_cast<size_t>( row ) * width * 4u;
                    if ( texture.Format == ImTextureFormat_RGBA32 )
                    {
                        Memory::copy( pTarget, pSource, static_cast<size_t>( width ) * 4u );
                        continue;
                    }
                    for ( uint32 column = 0; column < width; ++column )
                    {
                        pTarget[column * 4u + 0u] = kOpaqueChannel;
                        pTarget[column * 4u + 1u] = kOpaqueChannel;
                        pTarget[column * 4u + 2u] = kOpaqueChannel;
                        pTarget[column * 4u + 3u] = pSource[column];
                    }
                }
            }

            /**
             * @brief 그리기 목록을 버퍼에 놓는 차례입니다 — 목록마다 정점 칸 뒤에 인덱스 칸(16비트 둘이 한 칸, 홀수면 반 칸이 남는다)을 잇고, nullptr 항목은 건너뜁니다. 총 칸 수를 돌려줍니다.
             * @details 시작 칸을 정하는 쪽(`prepareFrame`)과 바이트를 쓰는 쪽(`writeDrawLists`)이 함께 지난다. @p visit 는 (목록, 정점 시작 칸, 인덱스 시작 칸)을 받는다.
             */
            template <typename TVisit>
            static size_t forEachDrawList( const vector<ImDrawData*>& listDrawData, TVisit&& visit )
            {
                size_t wordOffset = 0;
                for ( const ImDrawData* pDrawData : listDrawData )
                {
                    if ( pDrawData == nullptr )
                        continue;
                    for ( const ImDrawList* pList : pDrawData->CmdLists )
                    {
                        const size_t indexWordOffset = wordOffset + static_cast<size_t>( pList->VtxBuffer.Size ) * kVertexWords;
                        visit( *pList, wordOffset, indexWordOffset );
                        wordOffset = indexWordOffset + ( static_cast<size_t>( pList->IdxBuffer.Size ) + 1u ) / 2u;
                    }
                }
                return wordOffset;
            }

            /** @brief 보조 창의 스왑체인 크기(픽셀)입니다. 0 이면 1 로 둔다 — 스왑체인은 0 크기로 만들 수 없다. */
            static uint32 toPixels( float32 size, float32 scale ) { return MathUtil::max( 1u, static_cast<uint32>( size * ( scale > 0.0f ? scale : 1.0f ) ) ); }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorPlatformWindows, "Editor.PlatformWindows", "Editor floating windows (OS windows outside the main window) that have an RHI swap chain",
                         &ImGuiRendererInternal::tryGetPlatformWindows, Render );
    SW_AUTOMATION_WATCH( editorPlatformWindowFrames, "Editor.PlatformWindowFrames", "Times the editor drew a floating window into its own swap chain (cumulative)",
                         &ImGuiRendererInternal::tryGetPlatformWindowFrames, Render );

    struct ImGuiRenderer::Impl
    {
        /** @brief 그리기 목록 하나가 버퍼에서 시작하는 칸(uint 번호)입니다. */
        struct ListBase
        {
            uint32 _vertexWord{ 0 };
            uint32 _indexHalf{ 0 }; ///< 첫 인덱스의 16비트 칸 번호(uint 칸 번호 × 2)
        };
        /** @brief 텍스처 칸 하나입니다. ImGui 텍스처 ID 는 칸 번호 + 1 이다(0 은 ImGui 의 무효 ID). */
        struct TextureSlot
        {
            RHITextureSlot         _ownedTexture{}; ///< `_bOwned` 일 때 이 렌더러가 만든 텍스처(`_texture` · `_srv` 가 이것을 가리킨다)
            RHITextureHandle       _texture{ 0 };
            RHITextureSRVIndex     _srv{ kInvalidDescriptorIndex }; ///< 렌더 스레드가 등록한 bindless 번호(아직이면 무효)
            bool                   _bInUse{ false };
            bool                   _bOwned{ SW_FALSE };                                      ///< ImGui 동적 텍스처라 RHI 텍스처도 이 렌더러가 만들고 놓는다
            bool                   _bLinearTexel{ false };                                   ///< 샘플이 선형이라 셰이더가 다시 부호화한다(번호를 받을 때 `Texture2D::isSampledLinear` 로 정한다)
            RenderTargetColorSpace _renderTargetSpace{ RenderTargetColorSpace::Undeclared }; ///< 등록한 쪽이 알린 렌더 타깃 색 공간(렌더 타깃이 아니면 `Undeclared`)
        };
        /** @brief 이번 프레임에 칸 하나를 그릴 값입니다(`prepareFrame` 이 채우고 그리기가 잠금 없이 읽는다). */
        struct FrameTexture
        {
            RHITextureSRVIndex _srv{ kInvalidDescriptorIndex };
            bool               _bLinearTexel{ false };
        };
        /** @brief UI 스레드가 낸 ImGui 동적 텍스처 연산 하나입니다(`queueTextureUpdates`). 픽셀은 RGBA8 로 넓혀 복사해 두었다. */
        struct TextureOp
        {
            ENUM()
            enum class Type : uint8
            {
                Create,  ///< 칸 `_slot` 에 `_width` × `_height` 텍스처를 만들어 `_listByte` 를 올린다
                Update,  ///< 칸 `_slot` 텍스처의 (`_x`, `_y`) 구간에 `_listByte` 를 올린다
                Destroy, ///< 칸 `_slot` 을 비운다(텍스처 · 번호는 GPU 사용 뒤 놓인다)
            };
            Type          _type{ Type::Create };
            uint32        _slot{ 0 };
            uint32        _x{ 0 };
            uint32        _y{ 0 };
            uint32        _width{ 0 };
            uint32        _height{ 0 };
            vector<uint8> _listByte;
        };

        IRHIDevice*               _pDevice{ nullptr };
        RenderThread*             _pRenderThread{ nullptr };        ///< 보조 창 스왑체인의 생성 · 크기 변경 · 파괴를 맡긴다(빌림). 없으면 UI 스레드가 바로 한다
        RHIPipelineState          _pso{};                           ///< UI 대상 포맷의 PSO(캡처 텍스처 · 보조 창도 같은 포맷이다)
        RHIFormat                 _psoFormat{ RHIFormat::Unknown }; ///< `_pso` 를 만든(만들다 실패한) 포맷 — 스왑체인을 다시 만들어 UI 대상 포맷이 바뀌면 `prepareFrame` 이 다시 만든다
        RHICompiledGraphicsStages _stages{};                        ///< `_pso` 의 셰이더 스테이지 — 바이트코드는 포맷과 무관해, 포맷이 바뀌면 컴파일 없이 PSO 만 다시 만든다
        TaskSubsystem*            _pTasks{ nullptr };               ///< 셰이더 리로드 뒤의 컴파일을 맡는 작업 시스템(빌림 — 렌더 스레드에서는 에디터 범위로 찾지 않는다)
        /// @brief 워커가 짓는 리로드 뒤의 스테이지입니다. 없으면 nullptr 이다. 설 때까지 `_pso` 로 계속 그린다.
        shared_ptr<AsyncLoadResult<RHICompiledGraphicsStages>> _pRecompile;
        TaskGroupHandle                                        _recompileGroup{}; ///< `_pRecompile` 을 채우는 태스크 — 결정적 실행과 `shutdown` 이 기다린다
        /// @brief 셰이더 재컴파일 알림과 되돌림 보고의 창구입니다(개발 도구 — `gv_shaderHotReload` 이 꺼진 실행 · 자리만 둔 구성에서는 nullptr). 이 렌더러보다 오래 산다.
        ShaderHotReloadSubsystem*                  _pShaderHotReload{ nullptr };
        Subscription                               _shaderReloadSubscription{}; ///< `ShaderHotReloadSubsystem::subscribeRendererReload` — `shutdown` 이 놓는다
        RHIStructuredBuffer                        _wordBuffer{};               ///< 이번 프레임의 정점 · 인덱스(uint 칸)
        unordered_map<const ImDrawList*, ListBase> _mapListBase;                ///< 이번 프레임에 올린 목록의 시작 칸
        vector<FrameTexture>                       _listFrameTexture;           ///< 이번 프레임의 칸별 bindless 번호 · sRGB 여부(그리기가 잠금 없이 읽는다 — `prepareFrame` 이 채운다)
        /// @brief 패널이 등록한(이 렌더러가 만들지 않은) 텍스처마다 한 번 받은 bindless 번호입니다(렌더 스레드 전용). 번호는 텍스처 주인의 파괴가 놓는다 — 이 렌더러는
        ///        해제하지 않는다(늦은 해제가 다시 발급된 번호를 놓지 않게). 핸들은 세대가 있어 다시 쓰이지 않으므로 사라진 텍스처의 항목은 읽히지 않는다.
        unordered_map<RHITextureHandle, RHITextureSRVIndex> _mapForeignSRV;
        bool                                                _bShaderStale{ false };     ///< UI 셰이더가 다시 컴파일됐다 — 다음 `updatePSO` 가 워커에 다시 컴파일을 맡긴다(렌더 스레드만 쓴다)
        atomic<uint32>                                      _platformWindowFrames{ 0 }; ///< 보조 창에 그린 횟수(감시 값 `Editor.PlatformWindowFrames`) — 렌더 스레드가 올리고 게임 스레드가 읽는다

        mutable mutex                                  _textureMutex; ///< 칸 표 — UI 스레드(등록 · 해제 예약)와 렌더 스레드(번호 등록 · 반환)가 함께 쓴다
        vector<TextureSlot> _listTextureSlot           SW_GUARDED_BY( _textureMutex );
        IDAllocator<uint32, IDPolicy::Reuse> _freeSlot SW_GUARDED_BY( _textureMutex );
        vector<TextureOp> _listTextureOp               SW_GUARDED_BY( _textureMutex ); ///< UI 스레드가 낸 텍스처 연산(낸 순서) — 렌더 스레드의 `prepareFrame` 이 비운다
        vector<TextureOp>                              _listApplyingOp;                ///< 렌더 스레드가 적용 중인 연산(잠금 밖에서 쓰려고 바꿔 받는다 — 저장소를 다시 쓴다)
        EditorDrawReleaseQueue                         _drawReleaseQueue;
        WindowSwapChainBuilder                         _windowSwapChainBuilder;     ///< 스왑체인을 짓는 중인 보조 창(UI 스레드만 쓴다)
        WindowSwapChainCloser                          _windowSwapChainCloser;      ///< 닫는 중인 보조 창(UI 스레드만 쓴다)
        void ( *_pfnDestroyPlatformWindow )( ImGuiViewport* pViewport ){ nullptr }; ///< 플랫폼 백엔드의 창 부수기 — `destroyPlatformWindow` 가 감싼다

        /** @brief ImGui 렌더러 칸(`BackendRendererUserData`)에 건 렌더러의 상태입니다. 창 훅이 찾는다. 없으면 nullptr 입니다. */
        static Impl* findImpl()
        {
            ImGuiRenderer* const pRenderer = ImGuiRendererInternal::findRenderer();
            return pRenderer != nullptr ? pRenderer->_impl.get() : nullptr;
        }

        // 공개 함수의 몸통은 바깥 클래스(`ImGuiRenderer`)에 있고, 여기에는 여럿이 쓰는 도움 함수만 둔다.
        /** @brief 컴파일을 마친 @p inoutStages 로 지금 UI 대상 포맷(`IRHIDevice::getUITargetFormat`)의 PSO 를 만들어 바꿔 끼웁니다. 만들지 못하면 지금 PSO 를 그대로 두고 false 입니다. */
        [[nodiscard]] bool replacePSO( IRHIDevice& device, RHICompiledGraphicsStages& inoutStages );
        /**
         * @brief 프레임마다 PSO 를 지금 UI 대상 포맷과 셰이더에 맞춥니다(렌더 스레드, 패스 기록 밖). 셰이더를 컴파일하지 않는다 — 리로드 뒤의 컴파일은 워커가 하고, 설 때까지 앞의 PSO 로 그린다.
         * @details 결정적 실행은 같은 프레임에 같은 그림이 나오게 워커를 기다린다. 포맷만 바뀐 것은 가진 스테이지로 바로 만든다.
         */
        void updatePSO( IRHIDevice& device );
        /** @brief UI 셰이더의 컴파일을 워커에 맡깁니다. */
        void startRecompile( const IRHIDevice& device );
        /**
         * @brief 끝난 컴파일을 가져와 PSO 를 바꿔 끼웁니다.
         * @details 새 PSO 를 만들었을 때만 바꾼다 — 만들지 못하면 리로드 앞의 셰이더로 계속 그리고 그 사실을 리로드 알림에 싣는다
         *          (주 렌더러의 `RenderPSOCache::restore*PSO` 와 같은 규칙, DiligentCore `ReloadablePipelineState::Reload`).
         */
        void finishRecompile( IRHIDevice& device );
        /** @brief 셰이더 재컴파일 알림입니다(렌더 스레드, 주 렌더러가 PSO · 레이아웃을 고친 뒤). UI 셰이더가 바뀌었으면 다음 `updatePSO` 가 다시 컴파일하게 표시합니다. */
        void onShadersReloaded( const vector<string>& listShaderPath );

        /** @brief 빈 칸을 잡습니다(`_textureMutex` 안). */
        uint32 allocateSlot( RHITextureHandle texture, bool bOwned ) SW_REQUIRES_LOCK( _textureMutex );
        /** @brief 칸을 비웁니다. 이 렌더러가 만든 텍스처면 번호와 텍스처도 놓습니다(렌더 스레드). 패널 텍스처의 번호는 텍스처 주인의 파괴가 놓는다. */
        void freeSlot( IRHIDevice& device, uint32 slotIndex );
        /** @brief 텍스처 연산 하나를 적용합니다(렌더 스레드, 패스 기록 밖). 스테이징이 차 다음 프레임에 다시 내야 하면 false 입니다(구간 갱신의 `Busy`). */
        [[nodiscard]] bool applyTextureOp( IRHIDevice& device, TextureOp& op );
        /** @brief 그리기 명령의 텍스처 ID 를 이번 프레임의 bindless 번호 · sRGB 여부로 풉니다. 아직 없으면 번호가 무효입니다. */
        FrameTexture resolveTexture( uint64 textureID ) const;

        // ImGui 플랫폼 창 훅(UI 스레드). 창마다 RHI 스왑체인 하나(`ImGuiViewport::RendererUserData`).
        static void createWindowSwapChain( ImGuiViewport* pViewport );
        static void resizeWindowSwapChain( ImGuiViewport* pViewport, ImVec2 size );
        /**
         * @brief 플랫폼 백엔드의 창 부수기(`Platform_DestroyWindow`)를 감쌉니다. 보조 창은 숨기고 뷰포트에서 떼어 스왑체인과 함께 닫는 목록에 넣고, 메인 창의 뷰포트는 백엔드로 바로 넘깁니다.
         * @details 렌더러 쪽 훅(`Renderer_DestroyWindow`)이 아닌 까닭은, ImGui 가 그 훅에서 돌아오는 대로 OS 창을 부숴 스왑체인이 창보다 오래 남기 때문이다.
         */
        static void destroyPlatformWindow( ImGuiViewport* pViewport );
    };

    bool ImGuiRenderer::initialize( IRHIDevice* pRHIDevice )
    {
        Impl& impl = *_impl;
        if ( pRHIDevice == nullptr )
            return false;
        impl._pDevice       = pRHIDevice;
        impl._pRenderThread = editor::EditorSubsystem::findSubsystem<RenderThread>();
        impl._pTasks        = &editor::EditorSubsystem::getSubsystem<TaskSubsystem>();
        // 첫 PSO 는 프레임을 기록하기 전이라 이 스레드에서 컴파일까지 한다 — 그리기 전에 서지 않으면 에디터를 띄우지 않는다.
        const bool bCompiled = pRHIDevice->compilePipelineStages( ImGuiRendererInternal::makePSODesc( pRHIDevice->getUITargetFormat() ), impl._stages );
        if ( bCompiled == false || impl.replacePSO( *pRHIDevice, impl._stages ) == false )
        {
            SW_LOG_ERROR_ID( "ImGuiRenderer.PSOFailed", "The editor UI pipeline (%#) could not be created - see the shader error above", ImGuiRendererInternal::kShaderPath );
            impl._pDevice = nullptr;
            return false;
        }

        // 셰이더 재컴파일을 받는다 — UI PSO 는 주 렌더러의 저장소 밖에 있어 걸지 않으면 고친 `imgui.hlsl` 이 다시 띄울 때까지 보이지 않는다.
        impl._pShaderHotReload = editor::EditorSubsystem::findSubsystem<ShaderHotReloadSubsystem>();
        if ( impl._pShaderHotReload != nullptr )
        {
            impl._shaderReloadSubscription =
                impl._pShaderHotReload->subscribeRendererReload( SW_DELEGATE_METHOD( ShaderHotReloadSubsystem::RendererReloadDelegate, &ImGuiRenderer::Impl::onShadersReloaded, &impl ) );
        }

        ImGuiIO& io                = ImGui::GetIO();
        io.BackendRendererUserData = this; // 감시 값은 공개 접근자로, 창 훅은 `findImpl` 로 읽는다
        io.BackendRendererName     = "sw_rhi";
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasViewports;

        // 보조 창은 RHI 스왑체인이다. 그리기는 렌더 스레드가 한다(`renderPlatformWindows`) — ImGui 의 RenderPlatformWindowsDefault 를 부르지 않으므로 그리기 · 표시 훅은 비운다.
        ImGuiPlatformIO& platformIO       = ImGui::GetPlatformIO();
        platformIO.Renderer_CreateWindow  = &Impl::createWindowSwapChain;
        platformIO.Renderer_DestroyWindow = nullptr; // 창과 함께 닫는다(`destroyPlatformWindow`)
        platformIO.Renderer_SetWindowSize = &Impl::resizeWindowSwapChain;
        platformIO.Renderer_RenderWindow  = nullptr;
        platformIO.Renderer_SwapBuffers   = nullptr;
        impl._pfnDestroyPlatformWindow    = platformIO.Platform_DestroyWindow;
        if ( impl._pfnDestroyPlatformWindow != nullptr ) // 보조 창이 없는 플랫폼 백엔드(Wayland)는 비워 둔다
            platformIO.Platform_DestroyWindow = &Impl::destroyPlatformWindow;
        return true;
    }

    bool ImGuiRenderer::Impl::replacePSO( IRHIDevice& device, RHICompiledGraphicsStages& inoutStages )
    {
        const RHIFormat format             = device.getUITargetFormat();
        inoutStages._desc._arrRTVFormat[0] = format;
        RHIPipelineState rebuilt;
        if ( rebuilt.createGraphics( device, inoutStages ) == false )
            return false;
        _pso.release( &device ); // 옛 PSO 는 그것을 쓴 프레임의 GPU 완료 뒤에 놓인다(`IRHIDevice::releaseHandle`)
        _pso       = std::move( rebuilt );
        _psoFormat = format;
        return true;
    }

    void ImGuiRenderer::Impl::updatePSO( IRHIDevice& device )
    {
        if ( _bShaderStale && _pRecompile == nullptr ) // 짓는 중에 또 바뀌었으면 끝난 다음 프레임에 한 번 더 짓는다
            startRecompile( device );
        if ( _pRecompile != nullptr && _pRecompile->getState() != AsyncLoadState::Pending )
            finishRecompile( device );

        // HDR 이면 UI RT, SDR 이면 백버퍼 — 둘 다 이 포맷이다. 스왑체인을 다시 만들면(표면 상실 복원 · Android 표면 복귀) 표면이 다른 포맷을 줄 수 있다.
        const RHIFormat format = device.getUITargetFormat();
        if ( format == _psoFormat || replacePSO( device, _stages ) )
            return;
        // 포맷이 바뀐 PSO 는 쓸 수 없다. 포맷이나 셰이더가 바뀔 때까지 다시 만들지 않는다(프레임마다 같은 오류를 내지 않게).
        _pso.release( &device );
        _psoFormat = format;
        SW_LOG_ERROR_ID( "ImGuiRenderer.PSOFailed", "The editor UI pipeline (%#) could not be created - see the shader error above", ImGuiRendererInternal::kShaderPath );
    }

    void ImGuiRenderer::Impl::startRecompile( const IRHIDevice& device )
    {
        _bShaderStale = false;
        _pRecompile   = make_shared<AsyncLoadResult<RHICompiledGraphicsStages>>();
        // 장치는 `shutdown` 이 이 태스크를 기다린 뒤에 놓인다.
        TaskHandle task = _pTasks->emplaceTask( "EditorUIShaderCompile", SW_DELEGATE_LAMBDA( TaskDelegate, [pResult = _pRecompile, pDevice = &device, format = _psoFormat]()
        {
            const bool bCompiled = pDevice->compilePipelineStages( ImGuiRendererInternal::makePSODesc( format ), pResult->getValueToFill() );
            pResult->publish( bCompiled ? AsyncLoadState::Ready : AsyncLoadState::Failed );
        } ) );
        task.setPriority( Priority::Low );
        _pTasks->addToTaskGroup( _recompileGroup, task, "EditorUIShaderCompile" ); // 제출 전에 넣는다
        task.submit();
        if ( _pTasks->getWorkerCount() == 0 || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            _pTasks->waitTaskGroup( _recompileGroup, "EditorUIShaderCompile" );
    }

    void ImGuiRenderer::Impl::finishRecompile( IRHIDevice& device )
    {
        const shared_ptr<AsyncLoadResult<RHICompiledGraphicsStages>> pResult = std::move( _pRecompile );
        if ( pResult->getState() == AsyncLoadState::Ready && replacePSO( device, pResult->getValue() ) )
        {
            _stages = std::move( pResult->getValue() );
            return;
        }
        // 고치던 UI 셰이더 하나가 에디터 화면을 지우지 않는다.
        SW_LOG_ERROR_ID( "ImGuiRenderer.PSOKeptPrevious", "에디터 UI 파이프라인(%#)을 셰이더 리로드 뒤에 다시 만들지 못했다(위 셰이더 오류 참고) - 앞서 만든 PSO 로 계속 그린다",
                         ImGuiRendererInternal::kShaderPath );
        if ( _pShaderHotReload != nullptr )
            _pShaderHotReload->reportPipelineKept( _stages._desc, "editor UI" );
    }

    void ImGuiRenderer::Impl::onShadersReloaded( const vector<string>& listShaderPath )
    {
        for ( const string& shaderPath : listShaderPath )
        {
            // 알림의 경로는 컴파일 요청의 소스 경로다 — PSO 서술에 적은 경로와 같은 글이거나 그것으로 끝난다(주 렌더러의 `ShaderBindingLayoutCache::matchesShaderPath` 와 같은 부분 문자열 판정)
            if ( StringUtil::contains( shaderPath, ImGuiRendererInternal::kShaderPath, TextCase::IgnoreCase ) )
                _bShaderStale = true;
        }
    }

    void ImGuiRenderer::shutdown()
    {
        Impl& impl = *_impl;
        if ( impl._pDevice == nullptr )
            return;
        impl._shaderReloadSubscription.reset(); // 부르는 중인 재컴파일 알림이 돌아온 뒤에 끝난다 — 그 뒤로는 렌더 스레드가 이 렌더러를 부르지 않는다
        // 남은 보조 창을 닫는 목록에 넣고(ImGui 가 창마다 `destroyPlatformWindow` 를 부른다) 끝까지 부순다. 낸 스냅샷은 부르는 쪽이 다 그렸거나 버렸다(`ImGuiEditor::abandonPendingDraw`).
        if ( ImGui::GetCurrentContext() != nullptr )
            ImGui::DestroyPlatformWindows();
        impl._windowSwapChainCloser.finish();
        if ( impl._pRenderThread != nullptr )
            impl._pRenderThread->flushCommands(); // 맡긴 크기 변경 — 명령의 본문이 이 모듈의 코드라 모듈이 내려가기 전에 비운다
        impl._windowSwapChainBuilder.stop();

        // 렌더 스레드 · GPU 를 기다려 디바이스로 넘긴 해제를 모두 실행하고, 넘기지 않은 해제도 지금 실행한다(콜백이 이 렌더러를 가리킨다).
        impl._pDevice->waitIdle( RHIWaitIdleReason::Shutdown );
        impl._drawReleaseQueue.flushAll();
        // 렌더 스레드가 멈췄으니 새 컴파일은 나가지 않는다. 나간 것은 장치를 읽으므로 끝날 때까지 기다리고 결과는 버린다.
        if ( impl._recompileGroup.isValid() )
            impl._pTasks->waitTaskGroup( impl._recompileGroup, "EditorUIShaderCompile" );
        impl._recompileGroup = TaskGroupHandle{};
        impl._pRecompile.reset();

        if ( ImGui::GetCurrentContext() != nullptr )
        {
            for ( ImTextureData* pTexture : ImGui::GetPlatformIO().Textures )
            {
                if ( pTexture != nullptr && pTexture->Status != ImTextureStatus_Destroyed )
                {
                    pTexture->SetTexID( ImTextureID_Invalid );
                    pTexture->SetStatus( ImTextureStatus_Destroyed );
                }
            }
        }
        uint32 slotCount{ 0 };
        {
            scoped_lock<mutex> lock{ impl._textureMutex };
            impl._listTextureOp.clear(); // 적용하지 않은 연산 — 만들 칸은 아래에서 모두 비운다
            slotCount = static_cast<uint32>( impl._listTextureSlot.size() );
        }
        impl._listApplyingOp.clear();
        for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
        {
            impl.freeSlot( *impl._pDevice, slotIndex ); // GPU 가 비었다 — 바로 놓는다
        }
        {
            scoped_lock<mutex> lock{ impl._textureMutex };
            impl._listTextureSlot.clear();
            impl._freeSlot.clear();
        }
        impl._mapForeignSRV.clear();
        impl._wordBuffer.release( impl._pDevice );
        impl._pso.release( impl._pDevice );
        impl._psoFormat        = RHIFormat::Unknown;
        impl._bShaderStale     = false;
        impl._stages           = RHICompiledGraphicsStages{};
        impl._pTasks           = nullptr;
        impl._pShaderHotReload = nullptr; // 렌더 스레드를 비운 뒤다(위 `waitIdle`) — `updatePSO` 가 읽는 중이 아니다

        if ( ImGui::GetCurrentContext() != nullptr )
        {
            ImGuiIO& io                = ImGui::GetIO();
            io.BackendRendererUserData = nullptr;
            io.BackendRendererName     = nullptr;
            io.BackendFlags &= ~( ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasViewports );
            ImGuiPlatformIO& platformIO       = ImGui::GetPlatformIO();
            platformIO.Renderer_CreateWindow  = nullptr;
            platformIO.Renderer_SetWindowSize = nullptr;
            platformIO.Platform_DestroyWindow = impl._pfnDestroyPlatformWindow;
        }
        impl._pfnDestroyPlatformWindow = nullptr;
        impl._pRenderThread            = nullptr;
        impl._pDevice                  = nullptr;
    }

    void ImGuiRenderer::prepareFrame( const RHIUploadPhase& phase, const vector<ImDrawData*>& listDrawData )
    {
        Impl& impl         = *_impl;
        using Internal     = ImGuiRendererInternal;
        IRHIDevice& device = phase.getDevice();
        // 0) PSO 를 지금 UI 대상 포맷과 셰이더에 맞춘다. 그리기(`render`)는 열린 패스 안이라 여기서 한다. 만들지 못하면 `render` 가 PSO 없이 건너뛴다.
        impl.updatePSO( device );
        // 1) UI 스레드가 낸 ImGui 동적 텍스처 연산(글꼴 아틀라스) — 낸 순서로, 그리기 전에 적용한다. 그 ID 를 그리는 스냅샷은 연산보다 늦게 나왔다.
        {
            SW_EDITOR_PROFILE_SCOPE( "RT.Editor.textureOps" ); // 만들기의 올리기 대기(`uploadTexture2DAndWait`)까지 잰다
            {
                scoped_lock<mutex> lock{ impl._textureMutex };
                impl._listApplyingOp.swap( impl._listTextureOp );
            }
            for ( size_t index = 0; index < impl._listApplyingOp.size(); ++index )
            {
                if ( impl.applyTextureOp( device, impl._listApplyingOp[index] ) )
                    continue;
                // 스테이징이 찼다 — 남은 연산은 낸 순서를 지켜 다음 프레임에 다시 낸다(같은 칸의 갱신 · 파괴가 앞지르지 않게). 그사이 UI 스레드가 낸 것은 그 뒤다.
                scoped_lock<mutex> lock{ impl._textureMutex };
                impl._listTextureOp.insert( impl._listTextureOp.begin(), std::make_move_iterator( impl._listApplyingOp.begin() + static_cast<ptrdiff_t>( index ) ),
                                            std::make_move_iterator( impl._listApplyingOp.end() ) );
                break;
            }
            impl._listApplyingOp.clear();
        }

        // 2) 칸의 bindless 번호 — 패스 기록 밖(present 훅)이라 등록할 수 있다. 패널이 넘긴 텍스처는 내력을 모르므로 첫 업로드가 끝났는지 묻고, 끝나지 않았으면 이번 프레임은
        //    그 텍스처를 그리지 않고 다음 프레임에 다시 묻는다(뒤의 구간 갱신은 막지 않는다 — `RHITextureTransferSerials`). 이 렌더러가 만든 텍스처는 연산을 적용할 때 등록했다.
        {
            SW_EDITOR_PROFILE_SCOPE( "RT.Editor.textureSlots" );
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ impl._textureMutex };
            impl._listFrameTexture.resize( impl._listTextureSlot.size() );
            for ( size_t slotIndex = 0; slotIndex < impl._listTextureSlot.size(); ++slotIndex )
            {
                Impl::TextureSlot& slot = impl._listTextureSlot[slotIndex];
                // 패널 텍스처는 그 텍스처의 파괴가 번호를 놓는다 — 렌더 타깃을 다시 만들면(창 크기 변경) 칸이 놓인 번호를 들고 있다가 그 번호를 걸었다(GL "index N is not a registered
                // texture"). 매 프레임 살아 있는지 묻고, 파괴됐으면 번호 · 캐시를 버리고 이번 프레임은 그리지 않는다(다음 UI 프레임이 새 텍스처로 칸을 받는다).
                const bool bForeignGone = slot._bInUse && slot._bOwned == false && slot._srv != kInvalidDescriptorIndex && slot._texture != nullptr &&
                                          device.isTextureReadyToSample( slot._texture ) == false;
                if ( bForeignGone )
                {
                    impl._mapForeignSRV.erase( slot._texture );
                    impl._listFrameTexture[slotIndex] = Impl::FrameTexture{};
                    slot._srv                         = kInvalidDescriptorIndex;
                    slot._texture                     = nullptr;
                    continue;
                }
                const bool bNeedsSRV = slot._bInUse && slot._srv == kInvalidDescriptorIndex;
                if ( bNeedsSRV && slot._texture != nullptr )
                {
                    // 패널 텍스처는 텍스처마다 한 번만 등록한다 — 번호는 텍스처의 파괴가 놓으므로, 다시 열 때마다 등록하면 텍스처가 사는 동안 번호가 쌓인다.
                    const auto it = impl._mapForeignSRV.find( slot._texture );
                    if ( it != impl._mapForeignSRV.end() )
                    {
                        slot._srv = it->second;
                    }
                    else if ( device.isTextureReadyToSample( slot._texture ) )
                    {
                        slot._srv = device.registerBindlessTexture( slot._texture );
                        if ( slot._srv != kInvalidDescriptorIndex )
                            impl._mapForeignSRV[slot._texture] = slot._srv;
                    }
                    RHITextureInfo info{};
                    slot._bLinearTexel = slot._srv != kInvalidDescriptorIndex && device.describeTexture( slot._texture, info ) &&
                                         Texture2D::isSampledLinear( info._format, slot._renderTargetSpace );
                }
                impl._listFrameTexture[slotIndex] = slot._bInUse ? Impl::FrameTexture{ slot._srv, slot._bLinearTexel } : Impl::FrameTexture{};
            }
        }

        // 3) 그리기 목록 — 정점(uint 다섯) 다음에 16비트 인덱스를 그대로(uint 하나에 둘, 홀수면 남는 반 칸은 0) 목록마다 잇는다.
        //    여기서는 목록마다의 시작 칸만 정하고, 바이트는 아래에서 업로드 메모리에 바로 쓴다(`writeDrawLists`). 차례는 둘 다 `forEachDrawList` 하나가 정한다.
        SW_EDITOR_PROFILE_SCOPE( "RT.Editor.drawListUpload" );
        impl._mapListBase.clear();
        const size_t wordTotal = Internal::forEachDrawList( listDrawData, [&impl]( const ImDrawList& list, size_t vertexWord, size_t indexWord )
        {
            Impl::ListBase base{};
            base._vertexWord         = static_cast<uint32>( vertexWord );
            base._indexHalf          = static_cast<uint32>( indexWord * 2u );
            impl._mapListBase[&list] = base;
        } );
        if ( wordTotal == 0 )
            return;
        const uint32 wordCount = static_cast<uint32>( wordTotal );
        // 버퍼 늘리기 · 올리기를 `drawListUpload` 의 칸 정하기와 나눠 잰다.
        SW_EDITOR_PROFILE_SCOPE( "RT.Editor.drawListSubmit" );
        // 모자라면 `ensureCapacity` 가 1.5 배로 키워 다시 만든다(창이 커지며 프레임마다 조금씩 늘 때 다시 만들기를 줄인다).
        if ( impl._wordBuffer.ensureCapacity( &device, sizeof( uint32 ), wordCount, RHIBufferUsage::ShaderResource, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "ImGuiRenderer.BufferFailed", "Failed to create the editor UI buffer (%# words) - the editor UI is not drawn", wordCount );
            impl._mapListBase.clear();
            return;
        }
        // 프레임마다 통째로 올린다. 스냅샷의 목록에서 업로드 메모리로 바로 쓴다(`RHIStructuredBuffer::fill`) — 이어 붙인 사본을 거치면 UI 정점 · 인덱스 전부를 프레임마다 두 번 복사한다.
        const RHIBufferFillDelegate fillWords = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&listDrawData]( void* pDestination )
        { writeDrawLists( listDrawData, static_cast<uint32*>( pDestination ) ); } );
        // 못 올렸으면 버퍼는 지난 프레임 것이라 시작 칸과 맞지 않는다 — 이번 프레임은 UI 를 그리지 않는다(`render` 가 빈 표를 보고 빠진다).
        if ( impl._wordBuffer.fill( phase, wordCount * static_cast<uint32>( sizeof( uint32 ) ), fillWords ) != RHISubmitResult::Accepted )
            impl._mapListBase.clear();
    }

    void ImGuiRenderer::writeDrawLists( const vector<ImDrawData*>& listDrawData, uint32* pDestination )
    {
        (void)ImGuiRendererInternal::forEachDrawList( listDrawData, [pDestination]( const ImDrawList& list, size_t vertexWord, size_t indexWord )
        {
            const size_t     indexCount = static_cast<size_t>( list.IdxBuffer.Size );
            ImDrawIdx* const pIndex     = reinterpret_cast<ImDrawIdx*>( pDestination + indexWord );
            Memory::copy( pDestination + vertexWord, list.VtxBuffer.Data, ( indexWord - vertexWord ) * sizeof( uint32 ) );
            Memory::copy( pIndex, list.IdxBuffer.Data, indexCount * sizeof( ImDrawIdx ) );
            if ( indexCount % 2u != 0 )
                pIndex[indexCount] = 0; // 남는 반 칸 — 셰이더는 읽지 않지만 올리는 바이트를 정해 둔다
        } );
    }

    void ImGuiRenderer::render( IRHIDevice& device, const ImDrawData& drawData, span<const uint64> listExcludedTexture )
    {
        Impl& impl                               = *_impl;
        using Internal                           = ImGuiRendererInternal;
        IRHICommandContext* const pCmd           = device.getFrameStreamContext();
        const float32             framebufferW   = drawData.DisplaySize.x * drawData.FramebufferScale.x;
        const float32             framebufferH   = drawData.DisplaySize.y * drawData.FramebufferScale.y;
        const bool                bNoUpload      = impl._wordBuffer.isValid() == false || impl._mapListBase.empty();
        const bool                bNothingToDraw = pCmd == nullptr || impl._pso.isValid() == false || bNoUpload || framebufferW <= 0.0f || framebufferH <= 0.0f;
        if ( bNothingToDraw )
            return;

        // 정점은 셰이더가 구조 버퍼에서 꺼낸다 — 셰이더가 정점 입력을 받지 않아 PSO 의 입력 레이아웃이 비어 있다(정점 버퍼를 걸지 않는다).
        pCmd->setPipelineState( impl._pso._handle );
        pCmd->bindStructuredBuffer( impl._wordBuffer._srv, shaderslot::kPassBuffer ); // setPipelineState 가 슬롯 상태를 비운다 — PSO 뒤에 건다

        // 화면 좌표(DisplayPos 기준) → NDC. y 는 아래가 + 다(ImGui 와 RHI 의 화면 규약이 같다 — GL 은 클립 원점으로 맞춘다).
        Internal::RootConstants root{};
        root._scaleX  = 2.0f / drawData.DisplaySize.x;
        root._scaleY  = -2.0f / drawData.DisplaySize.y;
        root._offsetX = -1.0f - drawData.DisplayPos.x * root._scaleX;
        root._offsetY = 1.0f - drawData.DisplayPos.y * root._scaleY;
        // 렌더 스레드가 화면 대상으로 연 패스면 미리 돌린 이미지일 수 있다 — 게임 Canvas 와 같이 클립 위치는 셰이더가, 가위는 mapLogicalRect 가 돌린다.
        // 가위를 돌리는 크기는 열린 패스의 것이다. UI 스레드가 뜬 DisplaySize 는 창 크기가 바뀐 프레임에 대상과 어긋난다.
        const RHISurfaceRotation target = pCmd->getOpenPassSurfaceRotation();
        root._quarterTurns              = target.getQuarterTurns();

        RHITextureSRVIndex boundSRV{ kInvalidDescriptorIndex };             // 에뮬 백엔드의 t16 — 명령 대부분이 글꼴 아틀라스 하나라 바뀔 때만 다시 건다
        uint32             textureIndex{ constant::InvalidIndex::kUint32 }; // 건 텍스처의 셰이더 번호(`bindTextureParameter`)
        for ( const ImDrawList* pList : drawData.CmdLists )
        {
            const auto it = impl._mapListBase.find( pList );
            if ( it == impl._mapListBase.end() )
            {
                SW_LOG_ERROR_ONCE_ID( "ImGuiRenderer.ListNotPrepared", "An editor UI draw list was not prepared this frame (prepareFrame) - it is not drawn" );
                continue;
            }
            for ( const ImDrawCmd& cmd : pList->CmdBuffer )
            {
                if ( cmd.UserCallback != nullptr )
                {
                    // 상태를 되돌리라는 표지는 다음 명령이 PSO · 버퍼를 다시 걸지 않아도 된다 — 이 렌더러는 명령마다 루트 상수 · 가위만 바꾼다.
                    if ( cmd.UserCallback != ImDrawCallback_ResetRenderState )
                        cmd.UserCallback( pList, &cmd );
                    boundSRV = kInvalidDescriptorIndex; // 콜백이 t16 을 바꿨을 수 있다
                    continue;
                }
                const float32 clipMinX   = MathUtil::max( 0.0f, ( cmd.ClipRect.x - drawData.DisplayPos.x ) * drawData.FramebufferScale.x );
                const float32 clipMinY   = MathUtil::max( 0.0f, ( cmd.ClipRect.y - drawData.DisplayPos.y ) * drawData.FramebufferScale.y );
                const float32 clipMaxX   = MathUtil::min( framebufferW, ( cmd.ClipRect.z - drawData.DisplayPos.x ) * drawData.FramebufferScale.x );
                const float32 clipMaxY   = MathUtil::min( framebufferH, ( cmd.ClipRect.w - drawData.DisplayPos.y ) * drawData.FramebufferScale.y );
                const bool    bEmptyClip = clipMaxX <= clipMinX || clipMaxY <= clipMinY;
                if ( bEmptyClip || cmd.ElemCount == 0 )
                    continue;
                const uint64 textureID = static_cast<uint64>( cmd.GetTexID() );
                bool         bExcluded = false;
                for ( const uint64 excludedID : listExcludedTexture )
                {
                    bExcluded = bExcluded || excludedID == textureID;
                }
                if ( bExcluded )
                    continue; // 캡처에서 뺀 개발 겹치기 — 화면 그리기는 빈 목록을 넘겨 그대로 그린다
                const Impl::FrameTexture texture = impl.resolveTexture( textureID );
                const RHITextureSRVIndex srv     = texture._srv;
                if ( srv == kInvalidDescriptorIndex )
                    continue; // 아직 등록되지 않았거나(업로드 중) 해제한 텍스처 — 흰색으로 대신 그리지 않는다

                pCmd->setScissorRect( target.mapLogicalRect( RHILogicalRect{ static_cast<uint32>( clipMinX ), static_cast<uint32>( clipMinY ),
                                                                             static_cast<uint32>( clipMaxX - clipMinX ), static_cast<uint32>( clipMaxY - clipMinY ) } ) );
                root._vertexBase = it->second._vertexWord + cmd.VtxOffset * Internal::kVertexWords;
                root._indexBase  = it->second._indexHalf + cmd.IdxOffset;
                // 네이티브는 전역 번호, 에뮬은 머티리얼 칸 0 의 서수(MaterialTexture::sampleIndexTexture 가 고른다). 같은 텍스처를 이어 그리면 다시 걸지 않는다.
                if ( srv != boundSRV )
                    textureIndex = pCmd->bindTextureParameter( RHITextureParameter::makeMaterialSlot( 0 ), srv );
                boundSRV          = srv;
                root._texture     = textureIndex;
                root._linearTexel = texture._bLinearTexel ? 1u : 0u;
                pCmd->setGraphicsRootConstants( sizeof( root ) / sizeof( uint32 ), &root, 0 );
                // 명령 하나 = 드로우 하나(인덱스 하나 = 정점 하나, 셰이더 VSMain) — 시작 위치는 루트 상수로 넘겨 SV_VertexID 는 0 부터다.
                pCmd->drawInstanced( cmd.ElemCount, 1, 0, 0 );
            }
        }
        // 가위를 대상 전체로 되돌린다(같은 패스에서 뒤에 그리는 것이 있어도 잘리지 않게).
        const RHIPhysicalExtent physical = target.getPhysicalExtent();
        pCmd->setScissorRect( RHIScissorRect{ 0, 0, physical._width, physical._height } );
    }

    void ImGuiRenderer::renderPlatformWindows( IRHIDevice& device, EditorDrawDataSnapshot& snapshot )
    {
        Impl&                     impl = *_impl;
        IRHICommandContext* const pCmd = device.getFrameStreamContext();
        if ( pCmd == nullptr )
            return;
        for ( uint32 index = 0; index < snapshot.getPlatformWindowCount(); ++index )
        {
            // 스왑체인은 이 스냅샷이 다 그려지기 전에 부서지지 않고(`WindowSwapChainCloser`), 크기는 이 스레드가 프레임 사이에 바꾼다.
            IRHISwapChain* const pSwapChain = static_cast<IRHISwapChain*>( snapshot.getPlatformWindowRendererData( index ) );
            if ( device.prepareSwapChainImage( *pSwapChain ) == false )
                continue;
            // 열린 패스(메인 백버퍼)를 닫고 이 창의 백버퍼로 연다 — 열린 채로 다른 패스를 열면 Vulkan 이 레이아웃 전이를 서브패스 안에 기록한다.
            pCmd->endRenderPass();
            pCmd->beginRenderPass( RHIRenderPassBeginInfo::backBuffer( pSwapChain, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ) ); // 이 창의 백버퍼
            render( device, *snapshot.getPlatformWindowDrawData( index ) );
            pCmd->endRenderPass();
            impl._platformWindowFrames.fetch_add( 1, std::memory_order_relaxed );
        }
    }

    void* ImGuiRenderer::registerTexture( RHITextureHandle texture, RenderTargetColorSpace renderTargetSpace )
    {
        Impl& impl = *_impl;
        if ( texture == nullptr )
            return nullptr;
        scoped_lock<mutex> lock{ impl._textureMutex };
        const uint32       slotIndex                        = impl.allocateSlot( texture, false );
        impl._listTextureSlot[slotIndex]._renderTargetSpace = renderTargetSpace;
        return reinterpret_cast<void*>( static_cast<uintptr_t>( ImGuiRendererInternal::makeTextureID( slotIndex ) ) );
    }

    void ImGuiRenderer::unregisterTexture( void* pTextureID )
    {
        Impl&  impl = *_impl;
        uint32 slotIndex{ 0 };
        if ( ImGuiRendererInternal::tryGetSlotIndex( static_cast<uint64>( reinterpret_cast<uintptr_t>( pTextureID ) ), slotIndex ) == false )
            return;
        // 칸은 이미 낸 스냅샷이 다 그려진 뒤에 비운다 — 렌더 스레드가 그 스냅샷을 이 UI 프레임과 겹쳐 그린다. 패널 텍스처의 칸이라 RHI 자원은 놓지 않는다.
        impl._drawReleaseQueue.enqueue( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [pImpl = &impl, slotIndex]()
        {
            if ( pImpl->_pDevice != nullptr )
                pImpl->freeSlot( *pImpl->_pDevice, slotIndex );
        } ) );
    }

    uint32 ImGuiRenderer::Impl::allocateSlot( RHITextureHandle texture, bool bOwned )
    {
        uint32 slotIndex{ 0 };
        if ( _freeSlot.tryPop( slotIndex ) == false )
        {
            slotIndex = static_cast<uint32>( _listTextureSlot.size() );
            _listTextureSlot.emplace_back();
        }
        TextureSlot& slot       = _listTextureSlot[slotIndex];
        slot._texture           = texture;
        slot._srv               = kInvalidDescriptorIndex;
        slot._bInUse            = true;
        slot._bOwned            = bOwned;
        slot._bLinearTexel      = false;
        slot._renderTargetSpace = RenderTargetColorSpace::Undeclared;
        return slotIndex;
    }

    void ImGuiRenderer::Impl::freeSlot( IRHIDevice& device, uint32 slotIndex )
    {
        TextureSlot slot{};
        {
            scoped_lock<mutex> lock{ _textureMutex };
            if ( slotIndex >= _listTextureSlot.size() || _listTextureSlot[slotIndex]._bInUse == false )
                return;
            slot                        = std::move( _listTextureSlot[slotIndex] );
            _listTextureSlot[slotIndex] = TextureSlot{};
            _freeSlot.push( slotIndex );
        }
        // 패널이 등록한 텍스처 — 번호는 텍스처 주인의 파괴가 놓는다(IRHIDevice::registerBindlessTexture). 여기서 놓으면 파괴와 순서가 엇갈려 다시 발급된 번호를 놓는다.
        if ( slot._bOwned == false )
            return;
        // 이 렌더러가 만든 텍스처(ImGui 동적 텍스처) — 렌더 스레드의 패스 기록 밖에서 부른다. 번호 · 텍스처 해제는 백엔드가 GPU 사용 뒤로 미룬다.
        slot._ownedTexture.release( &device );
    }

    void ImGuiRenderer::queueTextureUpdates()
    {
        Impl& impl     = *_impl;
        using Internal = ImGuiRendererInternal;
        if ( ImGui::GetCurrentContext() == nullptr )
            return;
        for ( ImTextureData* pTexture : ImGui::GetPlatformIO().Textures )
        {
            if ( pTexture == nullptr )
                continue;
            if ( pTexture->Status == ImTextureStatus_OK || pTexture->Status == ImTextureStatus_Destroyed )
                continue;
            ImTextureData&  texture = *pTexture;
            Impl::TextureOp op{};
            uint32          slotIndex{ 0 };
            if ( texture.Status == ImTextureStatus_WantDestroy )
            {
                // 그 텍스처를 그렸을 수 있는 스냅샷이 다 지나간 뒤에(ImGui 가 세는 미사용 프레임) 낸다.
                if ( texture.UnusedFrames < Internal::kTextureDestroyDelayFrames )
                    continue;
                if ( Internal::tryGetSlotIndex( static_cast<uint64>( texture.TexID ), slotIndex ) )
                {
                    op._type = Impl::TextureOp::Type::Destroy;
                    op._slot = slotIndex;
                    scoped_lock<mutex> lock{ impl._textureMutex };
                    impl._listTextureOp.push_back( std::move( op ) );
                }
                texture.SetTexID( ImTextureID_Invalid );
                texture.SetStatus( ImTextureStatus_Destroyed );
                continue;
            }
            const bool bUpdateHasArea = texture.UpdateRect.w > 0 && texture.UpdateRect.h > 0;
            if ( texture.Status == ImTextureStatus_WantCreate )
            {
                op._type   = Impl::TextureOp::Type::Create;
                op._width  = static_cast<uint32>( texture.Width );
                op._height = static_cast<uint32>( texture.Height );
                Internal::copyRegion( texture, 0, 0, op._width, op._height, op._listByte );
                scoped_lock<mutex> lock{ impl._textureMutex };
                op._slot = impl.allocateSlot( nullptr, true ); // 텍스처는 렌더 스레드가 만들어 칸에 넣는다 — 그때까지 이 ID 의 그리기는 건너뛴다
                texture.SetTexID( Internal::makeTextureID( op._slot ) );
                impl._listTextureOp.push_back( std::move( op ) );
            }
            else if ( Internal::tryGetSlotIndex( static_cast<uint64>( texture.TexID ), slotIndex ) && bUpdateHasArea )
            {
                // ImTextureStatus_WantUpdates — 바뀐 구간을 감싼 사각형(UpdateRect) 하나를 올린다. 구간마다 올리면 구간마다 GPU 를 기다린다(새 글리프가 한 프레임에 여럿 붙는다).
                const ImTextureRect& rect = texture.UpdateRect;
                op._type                  = Impl::TextureOp::Type::Update;
                op._slot                  = slotIndex;
                op._x                     = rect.x;
                op._y                     = rect.y;
                op._width                 = rect.w;
                op._height                = rect.h;
                Internal::copyRegion( texture, op._x, op._y, op._width, op._height, op._listByte );
                scoped_lock<mutex> lock{ impl._textureMutex };
                impl._listTextureOp.push_back( std::move( op ) );
            }
            texture.SetStatus( ImTextureStatus_OK );
        }
    }

    bool ImGuiRenderer::Impl::applyTextureOp( IRHIDevice& device, TextureOp& op )
    {
        if ( op._type == TextureOp::Type::Destroy )
        {
            freeSlot( device, op._slot ); // 렌더 스레드 · 패스 기록 밖 — 백엔드가 GPU 사용 뒤로 미룬다
            return true;
        }
        if ( op._type == TextureOp::Type::Create )
        {
            RHITextureDesc desc{};
            desc._width             = op._width;
            desc._height            = op._height;
            desc._mipLevels         = 1;
            desc._format            = RHIFormat::R8G8B8A8_UNORM;
            desc._bIsShaderResource = 1;
            RHITextureSlot       created;
            RHITextureUploadDesc upload{};
            upload._pData      = op._listByte.data();
            upload._sizeBytes  = static_cast<uint32>( op._listByte.size() );
            upload._mipLevels  = 1;
            upload._arraySlice = 0;
            // 첫 그리기 전에 다 올린다 — 반쯤 올라간 아틀라스로 그린 프레임이 UI 캡처 골든을 흔들지 않게(에디터 전용 · 기동과 아틀라스 확장 때뿐이다).
            if ( created.ensure( device, desc, "ImGuiTexture" ) == RHITextureEnsureResult::Failed || RHITransferUtil::uploadTexture2DAndWait( device, created._texture, upload ) == false )
            {
                SW_LOG_ERROR_ID( "ImGuiRenderer.TextureCreateFailed", "Failed to create an editor UI texture (%#x%#) - its glyphs are not drawn", op._width, op._height );
                created.release( &device );
                return true; // 칸은 텍스처 없이 남는다 — 그 ID 의 그리기는 건너뛰고, ImGui 가 파괴를 내면 비운다
            }
            scoped_lock<mutex> lock{ _textureMutex };
            TextureSlot&       slot = _listTextureSlot[op._slot];
            slot._ownedTexture      = std::move( created );
            slot._texture           = slot._ownedTexture._texture;
            slot._srv               = slot._ownedTexture._srv;
            return true;
        }
        RHITextureHandle handle{ 0 };
        {
            scoped_lock<mutex> lock{ _textureMutex };
            handle = op._slot < _listTextureSlot.size() ? _listTextureSlot[op._slot]._texture : nullptr;
        }
        RHITextureRegionUploadDesc region{};
        region._pData     = op._listByte.data();
        region._sizeBytes = static_cast<uint32>( op._listByte.size() );
        region._x         = op._x;
        region._y         = op._y;
        region._width     = op._width;
        region._height    = op._height;
        // 등록된 텍스처의 구간 갱신이라 끝남을 기다리지 않는다 — 같은 텍스처의 전송은 낸 순서대로, 뒤에 낼 프레임 커맨드보다 먼저 실행된다(전송 계약 3, `Texture2D` 의 구간 갱신과 같다).
        const RHITransferSubmit submit = handle != nullptr ? device.submitTextureRegionUpload( handle, region ) : RHITransferSubmit{};
        if ( submit._result == RHISubmitResult::Busy )
            return false;
        if ( handle == nullptr || submit.isAccepted() == false )
            SW_LOG_ERROR_ONCE_ID( "ImGuiRenderer.TextureUpdateFailed", "Failed to update an editor UI texture region - new glyphs may be missing" );
        return true;
    }

    ImGuiRenderer::Impl::FrameTexture ImGuiRenderer::Impl::resolveTexture( uint64 textureID ) const
    {
        uint32 slotIndex{ 0 };
        if ( ImGuiRendererInternal::tryGetSlotIndex( textureID, slotIndex ) == false || slotIndex >= _listFrameTexture.size() )
            return FrameTexture{};
        return _listFrameTexture[slotIndex];
    }

    void ImGuiRenderer::Impl::createWindowSwapChain( ImGuiViewport* pViewport )
    {
        using Internal         = ImGuiRendererInternal;
        Impl* const pRenderer  = findImpl();
        const bool  bHasDevice = pRenderer != nullptr && pRenderer->_pDevice != nullptr;
        if ( bHasDevice == false || pViewport == nullptr )
            return;
        // 창 핸들은 플랫폼 백엔드가 아는 종류만 읽는다(Win32 HWND · X11 창) — Wayland 보조 창은 표면이 없어 만들지 않는다(다른 핸들로 대신하지 않는다).
        RHISwapChainDesc desc{};
        desc._extent = RHILogicalExtent{ Internal::toPixels( pViewport->Size.x, pViewport->FramebufferScale.x ), Internal::toPixels( pViewport->Size.y, pViewport->FramebufferScale.y ) };
#if defined( SW_PLATFORM_WINDOWS )
        desc._surfaceType   = NativeSurfaceType::Win32;
        desc._pWindowHandle = IImGuiPlatformBackend::tryGetViewportWin32Handle( pViewport );
#else
        X11SurfaceHandles x11Surface;
        if ( IImGuiPlatformBackend::tryGetViewportX11Surface( pViewport, x11Surface ) )
        {
            desc._surfaceType    = NativeSurfaceType::X11;
            desc._pWindowHandle  = reinterpret_cast<void*>( static_cast<uintptr_t>( x11Surface._window ) );
            desc._pWindowDisplay = x11Surface._pDisplay;
        }
#endif
        if ( desc._pWindowHandle == nullptr )
        {
            SW_LOG_ERROR_ID( "ImGuiRenderer.WindowHandleMissing", "An editor floating window has no Win32 or X11 handle - it is not drawn" );
            return;
        }
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.windowSwapChain" );
        // 다 지은 프레임의 `updateWindowSwapChains` 가 건다. 그때까지 칸이 비어 스냅샷이 이 창을 건너뛴다. 실패는 디바이스가 남긴다 — 그 창은 그리지 않는다.
        pRenderer->_windowSwapChainBuilder.request( *pRenderer->_pDevice, pRenderer->_pRenderThread, pViewport->ID, desc );
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            pViewport->RendererUserData = pRenderer->_windowSwapChainBuilder.finish( pViewport->ID ); // 창이 그려지기 시작하는 프레임이 OS 속도에 달리지 않게
    }

    void ImGuiRenderer::updateWindowSwapChains()
    {
        Impl&          impl = *_impl;
        ImGuiID        viewportID{ 0 };
        IRHISwapChain* pSwapChain{ nullptr };
        while ( impl._windowSwapChainBuilder.tryTakeBuilt( viewportID, pSwapChain ) )
        {
            ImGuiViewport* const pViewport = ImGui::FindViewportByID( viewportID );
            SW_ASSERT( pViewport != nullptr ); // 뷰포트가 사라지기 전에 파괴 훅이 불리고, 그 훅이 짓는 중인 것을 거둔다
            pViewport->RendererUserData = pSwapChain;
            if ( pSwapChain != nullptr )
                Impl::resizeWindowSwapChain( pViewport, pViewport->Size ); // 짓는 동안 바뀐 크기(같으면 디바이스가 아무것도 하지 않는다)
        }
        impl._windowSwapChainCloser.update();
    }

    void ImGuiRenderer::Impl::destroyPlatformWindow( ImGuiViewport* pViewport )
    {
        Impl* const pRenderer = findImpl();
        SW_ASSERT( pRenderer != nullptr && pViewport != nullptr ); // 이 훅은 `initialize` 와 `shutdown` 사이에만 걸려 있다
        if ( pViewport->ID == ImGui::GetMainViewport()->ID )
        {
            pRenderer->_pfnDestroyPlatformWindow( pViewport ); // 창은 호스트의 것이다 — 백엔드는 제 자료만 지운다
            return;
        }
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.closePlatformWindow" );
        IImGuiPlatformBackend::hideViewportWindow( pViewport );
        // ImGui 는 이 훅이 돌아오면 뷰포트의 창 칸이 비었다고 단언한다. OS 창은 뷰포트의 사본이 들고 있다가, 스왑체인이 사라진 뒤 백엔드의 훅에 그 사본을 넘긴다(훅은 창 칸만 읽는다).
        IRHISwapChain* const            pSwapChain = static_cast<IRHISwapChain*>( pViewport->RendererUserData );
        const shared_ptr<ImGuiViewport> pClosing   = make_shared<ImGuiViewport>( *pViewport );
        pClosing->RendererUserData                 = nullptr;
        pViewport->RendererUserData                = nullptr;
        pViewport->PlatformUserData                = nullptr;
        pViewport->PlatformHandle                  = nullptr;
        pViewport->PlatformHandleRaw               = nullptr;

        const WindowSwapChainCloser::DestroyWindowDelegate destroyWindow =
            SW_DELEGATE_LAMBDA( WindowSwapChainCloser::DestroyWindowDelegate, [pClosing, pfnDestroy = pRenderer->_pfnDestroyPlatformWindow]()
        { pfnDestroy( pClosing.get() ); } );
        optional<WindowSwapChainBuild> build = pRenderer->_windowSwapChainBuilder.release( pViewport->ID );
        if ( build.has_value() )
            pRenderer->_windowSwapChainCloser.close( *pRenderer->_pDevice, pRenderer->_pRenderThread, std::move( *build ), destroyWindow );
        else if ( pSwapChain != nullptr )
            pRenderer->_windowSwapChainCloser.close( *pRenderer->_pDevice, pRenderer->_pRenderThread, pRenderer->_drawReleaseQueue, *pSwapChain, destroyWindow );
        else
            destroyWindow(); // 스왑체인을 짓지 못한 창이다 — 그린 것이 없다
    }

    void ImGuiRenderer::Impl::resizeWindowSwapChain( ImGuiViewport* pViewport, ImVec2 size )
    {
        using Internal               = ImGuiRendererInternal;
        Impl* const pRenderer        = findImpl();
        const bool  bHasDevice       = pRenderer != nullptr && pRenderer->_pDevice != nullptr;
        const bool  bHasViewportData = pViewport != nullptr && pViewport->RendererUserData != nullptr;
        if ( bHasDevice == false || bHasViewportData == false )
            return;
        IRHISwapChain* const   pSwapChain = static_cast<IRHISwapChain*>( pViewport->RendererUserData );
        const RHILogicalExtent extent{ Internal::toPixels( size.x, pViewport->FramebufferScale.x ), Internal::toPixels( size.y, pViewport->FramebufferScale.y ) };
        if ( pRenderer->_pRenderThread == nullptr || pRenderer->_pRenderThread->isAttached() == false )
        {
            pRenderer->_pDevice->resizeSwapChain( *pSwapChain, extent );
            return;
        }
        // 지금 크기는 렌더 스레드의 값이라 여기서 견주지 않는다 — 같으면 디바이스가 거른다. 그 창을 닫아도 부수기는 이 명령보다 뒤에 맡겨져 포인터는 살아 있다(`WindowSwapChainCloser`).
        pRenderer->_pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pSwapChain, extent]( IRHIDevice& device )
        { device.resizeSwapChain( *pSwapChain, extent ); } ) );
    }

    ImGuiRenderer::ImGuiRenderer()
        : _impl{ make_unique<Impl>() }
    {
    }

    ImGuiRenderer::~ImGuiRenderer() = default;

    uint32 ImGuiRenderer::getPlatformWindowFrames() const
    {
        return _impl->_platformWindowFrames.load( std::memory_order_relaxed );
    }
    EditorDrawReleaseQueue& ImGuiRenderer::getDrawReleaseQueue()
    {
        return _impl->_drawReleaseQueue;
    }
} // namespace sw::editor

#include "ImGuiRenderer.cpp.gen.inl"
