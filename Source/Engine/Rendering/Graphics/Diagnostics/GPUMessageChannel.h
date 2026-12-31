/**
 * @file GPUMessageChannel.h
 * @brief 셰이더 메시지 채널의 CPU 쪽입니다 — 셰이더가 UAV 링에 적은 기록(메시지 번호 · 픽셀이나 스레드 · 정점 · 프리미티브 · 인자 넷)을 몇 프레임 뒤 비동기 되읽기로 읽어, 번호의 글로 풀어 로그로 냅니다.
 * @details 언리얼 ShaderPrint · ShaderDebug, 유니티 셰이더 printf 와 같은 자리다. HLSL 에는 문자열 형식이 없어 글자를 GPU 에서 만들지 않고 번호와 인자 비트만 적는다. 글은 셰이더에 그대로 쓰고
 *          컴파일이 번호로 바꾸며(`ShaderMessageText`), 여기서는 그 번호의 글을 셰이더 DDC 에서 찾는다(`ShaderCompiler::findMessageText`). 따로 등록하는 표는 없다.
 *          셰이더 쪽은 `Content/engine/resource/shaders/gpu/gpu_message.hlsli`(`SW_GPU_PRINT_TEXT` · `SW_GPU_LOG` · `SW_GPU_ASSERT`), 버퍼 배치는 `gpu_message_ids.hlsli` 하나다 —
 *          HLSL 과 이 파일이 같은 파일을 include 하므로 번호를 두 번 적지 않는다.
 *
 *          퍼뮤테이션이다. 켜는 스위치는 진단 정책(`RenderDiagnosticsPolicy::_bGPUMessages`, 개발 도구의 `-gv_gpuMessages=1`, 기본 끔)이고, 켜면 모든 패스가 셰이더에
 *          `SW_GPU_MESSAGES_ENABLED` 를 붙여 컴파일되고(`RenderPassTypeInfo::selectShader` — 쿠커와 같은 함수) 명령 컨텍스트가 PSO 를 걸 때마다 이 버퍼를 u7 에 건다
 *          (`IRHICommandContext::bindGPUMessageRing`). Shipping 은 `isRequested` 가 늘 거짓이라 define 도 PSO 변형도 바인딩도 생기지 않는다.
 *          필수 값(버퍼 · 컴퓨트 · 픽셀 쓰기 능력)이 없으면 오류로 멈춘다 — 메시지가 켜진 PSO 를 버퍼 없이 돌리는 길은 없다.
 *          정점 · 헐 · 도메인 · 지오메트리 단계의 쓰기는 없는 장치가 있어(`RHICapabilities::_bVertexPipelineShaderWrites`) 그 단계만 메시지 없이 컴파일하고 `initialize` 가 경고로 알린다.
 *
 *          버퍼는 상한 있는 링이다. 셰이더가 누적 카운터를 원자적으로 올려 순번을 받고 순번 % 용량 칸에 적는다(지우지 않는다 — 클리어 패스가 필요 없다). CPU 는 지난번 읽은 누적 수와의 차에서
 *          한 바퀴 넘어 덮인 수를 버려진 수로 세어 알린다. 출력을 고르는 값(픽셀 · 스레드 · 정점 · 프리미티브 · 로그 예산)은 CPU 가 프레임마다 머리 칸에 올린다(`updateControl`).
 * @note 슬롯 u7(`SW_SLOT_GPU_MESSAGE_UAV`)을 컴퓨트 · 그래픽스 단계가 함께 쓴다. SRV t 띠는 꽉 차 있어 t 가 아니라 u 다. DX11 의 그래픽스 단계는 기능 수준 11_1 이상이면 렌더 타깃 뒤의 u8 이고, 11_0 이면 u7 이라 렌더 타깃이 일곱 이하인 패스에서만 걸린다(binding_slots.hlsli 3 절).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"

#include "shared/gpu/gpu_message_ids.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;

    /** @brief 셰이더가 적은 기록 하나입니다(링 칸을 푼 값). */
    REFLECT( DevReflect )
    struct SW_API GPUMessageRecord
    {
        REFLECT_BODY( DevReflect );
        uint32 _id{ 0 };
        uint32 _x{ SW_GPU_MESSAGE_NO_COORD }; ///< 픽셀 x 또는 스레드 · 정점 · 프리미티브 번호
        uint32 _y{ SW_GPU_MESSAGE_NO_COORD }; ///< 픽셀 y 또는 번호의 종류(`SW_GPU_MESSAGE_NO_COORD` = 스레드, `SW_GPU_MESSAGE_Y_VERTEX`, `SW_GPU_MESSAGE_Y_PRIMITIVE`)
        uint32 _arrArgument[SW_GPU_MESSAGE_ARGUMENT_COUNT]{};

        /** @brief 기록을 낸 곳을 로그에 실을 글("pixel 3,4" · "vertex 7" …)로 @p pOut 에 씁니다(넘치면 자른다). */
        void formatLocation( utf8* pOut, uint32 capacity ) const;

    private:
        /** @brief 픽셀 셰이더의 기록이면 true 입니다. 종류 표지 셋은 가장 큰 세 값이고 `SW_GPU_MESSAGE_Y_PRIMITIVE` 가 그 가운데 가장 작다. */
        FUNCTION( TestCallable )
        bool isPixel() const { return _y < SW_GPU_MESSAGE_Y_PRIMITIVE; }
    };

    /**
     * @struct GPUMessageRingRead
     * @brief 한 번 읽은 링에서 새로 찾은 기록과 버려진 수입니다. 링 버퍼 배치(`gpu_message_ids.hlsli`)를 푸는 `read` 가 만든다 — GPU 없이 테스트한다.
     */
    struct SW_API GPUMessageRingRead
    {
        static constexpr uint32 kRecordBase = SW_GPU_MESSAGE_HEADER_UINTS + SW_GPU_MESSAGE_BUDGET_SLOTS; ///< 첫 기록 칸의 uint 위치

        vector<GPUMessageRecord> _listRecord;
        uint32                   _counter{ 0 }; ///< 읽은 사본의 누적 카운터 — 다음 읽기의 `processedCounter`
        uint32                   _dropped{ 0 }; ///< 한 바퀴 넘어 덮였거나 쓰다 만 칸의 수

        /**
         * @brief 링 사본 @p pWords 에서 @p processedCounter 뒤의 새 기록을 순번 순서로 꺼냅니다.
         * @details 누적 카운터는 32 비트로 돈다 — 차를 부호 없는 뺄셈으로 구해 한 바퀴 돌아도 맞는다. 용량을 넘은 수와 순번이 맞지 않는 칸(쓰다 만 칸 · 더 뒤의 기록이 덮은 칸)은 버려진 수다.
         * @param wordCount `SW_GPU_MESSAGE_BUFFER_UINTS` 보다 작으면 아무것도 꺼내지 않고 카운터를 @p processedCounter 그대로 돌려준다.
         */
        [[nodiscard]] static GPUMessageRingRead read( const uint32* pWords, uint32 wordCount, uint32 processedCounter );
    };

    /** @brief `SW_GPU_PRINT_TEXT` 가 고를 픽셀 · 스레드 · 정점 · 프리미티브입니다(`gpu.inspect x y` · `gpu.thread n` · `gpu.vertex n` · `gpu.primitive n`). 고르지 않은 칸은 `SW_GPU_MESSAGE_NO_COORD` 다. */
    struct GPUMessageSelection
    {
        uint32 _pixelX{ SW_GPU_MESSAGE_NO_COORD };
        uint32 _pixelY{ SW_GPU_MESSAGE_NO_COORD };
        uint32 _thread{ SW_GPU_MESSAGE_NO_COORD };
        uint32 _vertex{ SW_GPU_MESSAGE_NO_COORD };
        uint32 _primitive{ SW_GPU_MESSAGE_NO_COORD };
    };

    static_assert( SW_GPU_MESSAGE_BUFFER_UINTS == SW_GPU_MESSAGE_HEADER_UINTS + SW_GPU_MESSAGE_BUDGET_SLOTS + SW_GPU_MESSAGE_RING_CAPACITY * SW_GPU_MESSAGE_RECORD_UINTS, "메시지 버퍼 크기가 배치와 다르다" );
    static_assert( SW_GPU_MESSAGE_CONTROL_UINTS == ( SW_GPU_MESSAGE_HEADER_UINTS - 1 ) + SW_GPU_MESSAGE_BUDGET_SLOTS, "제어 구간은 머리 [1..7] 과 예산 칸 전부다" );
    static_assert( SW_GPU_MESSAGE_RECORD_ARGUMENT0 + SW_GPU_MESSAGE_ARGUMENT_COUNT == SW_GPU_MESSAGE_RECORD_SEQUENCE && SW_GPU_MESSAGE_RECORD_SEQUENCE + 1 == SW_GPU_MESSAGE_RECORD_UINTS, "기록 칸 배치가 크기와 다르다" );

    static_assert( SW_GPU_MESSAGE_Y_PRIMITIVE < SW_GPU_MESSAGE_Y_VERTEX && SW_GPU_MESSAGE_Y_VERTEX < SW_GPU_MESSAGE_NO_COORD, "isPixel 은 가장 작은 종류 표지와 견준다" );

    /**
     * @class GPUMessageChannel
     * @brief 메시지 링 버퍼 하나와 그 되읽기 · 로그입니다. 렌더 스레드 하나가 쓴다(`FrameRenderState` 가 갖는다 — 프리패스의 컴퓨트와 그래프의 그래픽스 패스가 함께 쓴다).
     * @details 언리얼 `FShaderPrintData`(뷰가 갖는 출력 버퍼 + 다음 프레임 되읽기)와 같은 자리다.
     */
    class SW_API GPUMessageChannel
    {
    public:
        GPUMessageChannel();
        ~GPUMessageChannel();
        GPUMessageChannel( const GPUMessageChannel& )            = delete;
        GPUMessageChannel& operator=( const GPUMessageChannel& ) = delete;

        /** @brief 이 실행이 셰이더 메시지를 요구하는지입니다 — 진단 정책(`RenderDiagnostics::get`)이 켰을 때만 참입니다. Shipping 은 늘 거짓입니다. PSO define 이 이 값으로 정해집니다. */
        [[nodiscard]] static bool isRequested();

        /**
         * @brief 링 버퍼(0 으로 채운 UAV 구조 버퍼)와 되읽기 고리를 만듭니다. `isRequested` 가 거짓이면 아무것도 만들지 않고 true 입니다.
         * @return 요구됐는데 만들지 못하면(컴퓨트 · 그래픽스 셰이더 쓰기 능력이 없거나 버퍼 실패) false 이며 이유를 로그로 남깁니다 — 호출한 쪽은 초기화를 실패로 끝냅니다.
         */
        [[nodiscard]] bool initialize( IRHIDevice* pDevice );
        /** @brief 버퍼와 고리를 놓습니다. 여러 번 불러도 안전합니다. */
        void shutdown();
        /** @brief 버퍼가 만들어져 있는지입니다. */
        bool isActive() const { return _buffer.isValid(); }

        /**
         * @brief 이번 프레임의 선택과 로그 예산을 머리 칸에 올리고 예산 칸을 0 으로 되돌립니다. 프레임 기록 앞(열린 렌더 패스가 없을 때) 한 번 부릅니다.
         * @details 누적 카운터(머리 [0])는 건드리지 않는다 — GPU 만 쓴다. 업로드는 프레임 순서로 큐에 들어가 앞 프레임의 기록 뒤 · 이번 프레임의 기록 앞에 놓인다.
         */
        void updateControl( const RHIUploadPhase& phase, const GPUMessageSelection& selection, uint32 logBudget );
        /**
         * @brief 링을 셰이더가 쓰는 UAV 상태로 옮기고 장치에 이번 프레임의 링으로 둡니다. `updateControl`(업로드) 뒤 · 프레임 그래프 앞에 한 번 부릅니다.
         * @details 이 뒤에 거는 PSO 마다 명령 컨텍스트가 링을 건다. 꺼져 있으면 장치의 링을 비운다(다른 렌더러가 둔 링에 적지 않게).
         */
        void transitionForWrite( IRHIDevice& device, IRHICommandList& commands ) const;
        /** @brief 링의 앞뒤를 가르는 전역 장벽 함수입니다(`setRingBarrier`). */
        using RingBarrierFunction = void ( * )( IRHICommandList& commands );
        /**
         * @brief 링을 쓰기 시작하기 전과 되읽기 앞에 부를 전역 장벽을 정합니다. nullptr 이면 부르지 않는다(배포는 늘 nullptr — `IRHICommandList::fullBarrier` 가 개발 구성에만 있다).
         * @details Vulkan 의 UAV 상태 전이는 프래그먼트 · 컴퓨트 단계만 덮어(`VulkanRHIBarrier.h`) 정점 ~ 지오메트리 단계의 쓰기가 되읽기 복사에, 선택 칸의 업로드가 그 단계의 읽기에 보인다는 보장이 없다.
         *          전이 표에 그 단계를 더하면 메시지와 무관한 모든 UAV 전이가 정점 단계를 막아 타일 기반 GPU 가 느려지므로 이 채널만 넓게 막는다.
         *          출처: https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-pipeline-stages (접근 범위는 마스크에 적은 단계의 접근만 덮는다)
         */
        void setRingBarrier( RingBarrierFunction pfn ) { _pfnRingBarrier = pfn; }
        /** @brief 이 프레임의 메시지 디스패치가 모두 끝난 뒤 한 번 부릅니다. 링 전체를 읽기 버퍼로 복사하는 명령을 넣습니다(프레임 번호가 요청의 tag 다). */
        void requestReadback( IRHICommandList& commands );
        /**
         * @brief 도착한 가장 최근 사본을 읽어 새 기록을 로그로 냅니다(메시지 id 별로 묶는다). 몇 프레임 늦게 도착한다.
         * @details 처음 보는 번호의 글은 워커가 DDC 에서 읽는다(렌더 스레드의 패킷 실행은 디스크를 만지지 않는다). 그 기록은 글이 온 뒤의 `poll` 이 낸다.
         */
        void poll();

    private:
        /** @brief 워커가 DDC 에서 채우는 글 하나입니다. 태스크와 나눠 쥔다. */
        using TextRead = AsyncLoadResult<ShaderMessageText>;
        /** @brief 한 번의 읽기에서 메시지 번호 하나로 묶은 기록입니다. */
        struct Group
        {
            GPUMessageRecord _first;
            uint32           _count{ 0 };
            uint64           _frame{ 0 };
        };

        /** @brief 도착한 사본을 읽어 `_listPending` 에 묶음을 더하고, 처음 보는 번호의 글 읽기를 워커에 맡깁니다. */
        void collectArrived();
        /** @brief 글이 온 묶음을 로그로 내고 `_listPending` 에서 뺍니다. */
        void                               reportPending();
        static void                        reportGroup( const Group& group, const TextRead& textRead );
        [[nodiscard]] shared_ptr<TextRead> launchTextRead( uint32 id );

    private:
        IRHIDevice*         _pDevice;
        RHIStructuredBuffer _buffer;
        AsyncBufferReadback _readback;
        vector<uint8>       _listPollByte; ///< `poll` 이 되읽기와 맞바꾸는 그릇(프레임마다 다시 잡지 않게)
        vector<uint32>      _listPollWord; ///< `poll` 이 바이트를 32 비트 칸으로 옮겨 담는 버퍼(재사용)
        uint64              _frameSerial;
        uint32              _processedCounter; ///< 지난번까지 읽은 누적 기록 수(셰이더 카운터와 같은 축, 32 비트로 돈다)
        /// @brief 지금까지 본 메시지 번호의 글입니다(DDC 를 번호마다 한 번만 찾는다). 찾지 못한 번호는 `Failed` 로 든다.
        unordered_map<uint32, shared_ptr<TextRead>> _mapText;
        vector<Group>                               _listPending;    ///< 읽었지만 글을 기다리느라 아직 내지 않은 묶음(읽은 순서)
        TaskGroupHandle                             _textTaskGroup;  ///< 낸 글 읽기. `shutdown` 이 기다린다
        RingBarrierFunction                         _pfnRingBarrier; ///< `setRingBarrier`
    };
} // namespace sw
