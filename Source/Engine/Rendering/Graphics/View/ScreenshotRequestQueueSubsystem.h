/**
 * @file ScreenshotRequestQueueSubsystem.h
 * @brief 스크린샷 요청의 우편함입니다 — 게임 스레드 · 개발 명령 · 에디터가 요청을 넣고 렌더 스레드가 꺼내 쓴 뒤 결과를 알립니다.
 * @details 엔진 범위의 서비스(선택 행)입니다. 요청하는 쪽은 정적 창구(`requestScreenshot` · `findScreenshotResult` …)를 부르고, 창구가 엔진 범위에서 우편함을 찾는다.
 *          우편함은 엔진 범위와 함께 서고 사라지므로 엔진을 다시 세우면 표 · 장부가 비어 시작하고, 우편함이 없는 호스트(전용 서버)에서는 요청을 오류로 알리고 버립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 요청 표 하나의 상태입니다(`ScreenshotRequestQueueSubsystem::findResult` · `findScreenshotResult`). */
    ENUM()
    enum class ScreenshotTicketState : uint8
    {
        Pending, ///< 아직 처리하지 않았다
        Written, ///< 파일을 썼다(바이트 요청이면 PNG 바이트를 만들어 표에 두었다 — `takePNGBytes`)
        Failed,  ///< 처리했지만 쓰지 못했다(읽기 · 쓰기 실패, 줄이 넘쳤다)
        Unknown, ///< 받은 적이 없거나 결과 기록 창(`kResultHistoryCount`)을 벗어났다
    };

    /** @brief 요청한 사진을 어디로 내는지입니다. */
    ENUM()
    enum class ScreenshotOutput : uint8
    {
        File,     ///< `_path` 에 이미지 파일(확장자가 `.png` 면 PNG, 아니면 PPM)로 쓴다
        PNGBytes, ///< PNG 바이트로 그 표에 둔다(`takePNGBytes`) — `_path` 는 비었다. 파일을 거치지 않는다(언리얼 `ReadPixels` 처럼 픽셀을 메모리로 받는다)
    };

    /**
     * @struct ScreenshotRequest
     * @brief 렌더 스레드가 우편함에서 꺼낸 요청 하나입니다.
     */
    struct ScreenshotRequest
    {
        AbsolutePath     _path;                                ///< 쓸 파일 경로. 바이트 요청이면 비었다
        string           _name;                                ///< 로그에 남길 이름(파일이면 그 경로 글)
        RHITextureHandle _texture{ 0 };                        ///< 0 이면 화면에 나간 이미지(Present 결과), 아니면 그 렌더 타깃
        RHIFormat        _format{ RHIFormat::R8G8B8A8_UNORM }; ///< `_texture` 의 포맷
        uint32           _ticket{ 0 };                         ///< `requestFile` · `requestPNGBytes` 가 돌려준 표 — 끝 알림(`reportCompleted`)이 이 표로 결과를 남긴다
        ScreenshotOutput _output{ ScreenshotOutput::File };
    };

    /** @brief 패킷 사진을 찍는 프레임의 자동 노출입니다. */
    ENUM()
    enum class PacketScreenshotExposure : uint8
    {
        AsDrawn, ///< 그 프레임의 노출 그대로다(적응 중이면 적응 중인 그림)
        /// 그 프레임의 측정값으로 바로 맞춘다(노출 기록만 버린다, `RenderViewSettings::_bInstantExposure`). 렌더 정착 사진은 이것이라, 앞서 적응해 온 길(에셋이 언제 왔는지)이 사진에 남지 않는다
        Instant,
    };

    /** @brief 다음 패킷에 맡기는 사진 하나입니다(`ScreenshotRequestQueueSubsystem::requestForNextPacket`). */
    struct PacketScreenshotRequest
    {
        AbsolutePath             _path;
        PacketScreenshotExposure _exposure{ PacketScreenshotExposure::AsDrawn };
    };

    class ScreenshotRequestQueueSubsystem;

    /**
     * @class PacketScreenshotClaim
     * @brief 패킷이 실은 사진 하나(`ScreenshotRequestQueueSubsystem::takeForPacket`)와 그 끝 알림 의무입니다. 옮기기만 됩니다.
     * @details 기다리는 쪽(시나리오 `<Screenshot>`)은 처리 수로 끝을 안다. 그래서 그리지 않고 끝나는 길(컨텍스트 실패 · 프레임 스트림 없음 · 장치 없는 제출 · 렌더 스레드 없음)
     *          모두가 알려야 한다. 출구마다 알림을 부르는 대신 `complete` 없이 사라지거나 덮이면 "쓰지 못함" 으로 알린다(`std::promise` 가 값 없이 사라지면 `broken_promise` 를 남기는 것과 같다).
     */
    class SW_API PacketScreenshotClaim
    {
    public:
        PacketScreenshotClaim() = default;
        ~PacketScreenshotClaim() { complete( false ); }
        PacketScreenshotClaim( const PacketScreenshotClaim& )            = delete;
        PacketScreenshotClaim& operator=( const PacketScreenshotClaim& ) = delete;
        PacketScreenshotClaim( PacketScreenshotClaim&& other ) noexcept;
        /** @brief 들고 있던 사진은 "쓰지 못함" 으로 알린 뒤 @p other 의 것을 받습니다. */
        PacketScreenshotClaim& operator=( PacketScreenshotClaim&& other ) noexcept;

        /** @brief 실은 사진이 없으면 true 입니다. */
        [[nodiscard]] bool empty() const { return _pMailbox == nullptr; }
        /** @brief 쓸 파일입니다(`empty` 면 빈 경로). */
        const AbsolutePath& getPath() const { return _path; }
        /** @brief 그 프레임의 자동 노출입니다(`empty` 면 `AsDrawn`). */
        PacketScreenshotExposure getExposure() const { return _exposure; }
        /** @brief 처리했음을 우편함에 알리고 빕니다(@p bWritten 이 false 면 경고도 남긴다). 비었으면 아무것도 하지 않는다. */
        void complete( bool bWritten );

    private:
        friend class ScreenshotRequestQueueSubsystem;
        PacketScreenshotClaim( PacketScreenshotRequest request, ScreenshotRequestQueueSubsystem& mailbox );

    private:
        AbsolutePath                     _path;
        ScreenshotRequestQueueSubsystem* _pMailbox{ nullptr }; ///< 우편함은 공유 단계(Shared) 서비스라 패킷을 든 렌더러 서비스(Startup)보다 오래 산다
        PacketScreenshotExposure         _exposure{ PacketScreenshotExposure::AsDrawn };
    };

    /**
     * @class ScreenshotRequestQueueSubsystem
     * @brief 스크린샷 요청 줄과 처리 결과(표마다의 결과 · 처리한 수)를 든 서비스입니다.
     * @details 요청은 받은 차례로 처리하고(덮어쓰지 않는다), 요청마다 표를 돌려줘 기다리는 쪽이 제 결과만 읽는다 — 개발 명령 · 에디터 버튼 · 시작 인자 사진이 한 실행에서
     *          함께 요청해도 남의 결과를 제 것으로 읽지 않는다. 모든 함수는 어느 스레드에서 불러도 됩니다.
     */
    REFLECT( DevReflect )
    class SW_API ScreenshotRequestQueueSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 서브시스템 이름입니다. 초기화하거나 종료할 것이 없고, 수명만 컬렉션이 정합니다. */
        SW_SUBSYSTEM_NAME( "ScreenshotRequestQueueSubsystem", MemoryTag::RenderCPU );

        ScreenshotRequestQueueSubsystem()                                                    = default;
        ~ScreenshotRequestQueueSubsystem() override                                          = default;
        ScreenshotRequestQueueSubsystem( const ScreenshotRequestQueueSubsystem& )            = delete;
        ScreenshotRequestQueueSubsystem& operator=( const ScreenshotRequestQueueSubsystem& ) = delete;

        /** @brief 처리를 기다릴 수 있는 요청 수입니다. 넘치면 새 요청을 받지 않고 실패로 남긴다(요청을 매 프레임 내는 결함이 메모리를 끝없이 늘리지 않게). */
        static constexpr uint32 kMaxPendingCount = 16;
        /** @brief 표마다의 결과를 기억하는 수입니다. 이보다 오래된 표는 `Unknown` 이다. */
        static constexpr uint32 kResultHistoryCount = 32;

        /**
         * @brief 다음에 그리는 프레임의 이미지를 @p filePath 에 쓰도록 요청합니다. 확장자가 `.png` 면 PNG, 아니면 PPM 입니다.
         * @details @p sourceTexture 가 0이면 화면에 나간 이미지(Present 결과이며, 에디터면 주 출력으로 게임 뷰가 보이면 게임 뷰, 아니면 씬 뷰)를 읽고,
         *          아니면 그 렌더 타깃(포맷 @p sourceFormat)을 읽습니다. 주 출력이 아닌 에디터 씬 뷰가 그 경우입니다.
         *          렌더 스레드가 받은 차례로 처리한다(`RenderThread`). Present 캡처는 켠 프레임에 아직 비어 있을 수 있어서, 캡처를 켜고 한 프레임을 더 그린 뒤 `endFrame` 다음에 읽습니다.
         * @return 이 요청의 표입니다 — 결과는 `findScreenshotResult` 로 읽는다. 우편함이 없는 호스트면 오류를 남기고 0(`Unknown`)입니다.
         */
        static uint32 requestScreenshot( const AbsolutePath& filePath, RHITextureHandle sourceTexture = nullptr, RHIFormat sourceFormat = RHIFormat::R8G8B8A8_UNORM );
        /** @brief 표 @p ticket 의 요청 상태입니다(`requestScreenshot` 의 반환). 우편함이 없으면 `Unknown` 입니다. */
        [[nodiscard]] static ScreenshotTicketState findScreenshotResult( uint32 ticket );
        /**
         * @brief 렌더 타깃 @p sourceTexture(포맷 @p sourceFormat)를 읽어 PNG 바이트로 받을 요청을 넣고 그 표를 돌려줍니다 — 파일을 거치지 않는다. 파일 요청과 같은 줄 · 같은 표다.
         * @details 끝은 `findScreenshotResult( 표 )` 가 알리고, 결과는 `takeScreenshotPNGBytes( 표, … )` 로 받는다(언리얼 `FScreenshotRequest` 의 전역 마지막 결과 대신 요청 핸들 하나로 묻는다).
         * @return 우편함이 없거나 @p requestName 이 비면 오류를 남기고 0(표 없음)입니다.
         */
        [[nodiscard]] static uint32 requestScreenshotPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat );
        /** @brief 바이트 요청 표 @p ticket 이 성공했으면 PNG 바이트를 @p outPNGBytes 로 옮기고 true 입니다(한 번만 받는다). 우편함이 없으면 false 입니다. */
        [[nodiscard]] static bool takeScreenshotPNGBytes( uint32 ticket, vector<uint8>& outPNGBytes );

        /** @brief 줄 맨 앞의 요청을 꺼냅니다. 요청이 없으면 false 입니다. */
        [[nodiscard]] bool take( ScreenshotRequest& outRequest );
        /**
         * @brief 표 @p ticket 의 요청을 처리했음을 알립니다(성공과 실패 모두). 결과는 그 표로만 읽는다(`findResult`).
         * @param pngBytes 바이트 요청이 성공했을 때의 PNG 바이트입니다(`takePNGBytes`). 파일 요청과 실패는 비워 둔다.
         */
        void reportCompleted( uint32 ticket, bool bWritten, vector<uint8> pngBytes = {} );
        /** @brief 받았지만 아직 처리하지 않은 요청(`requestFile` 으로 넣고 `reportCompleted` 전)이나 패킷에 싣지 않은 패킷 사진이 있으면 true 입니다. */
        [[nodiscard]] bool hasUnfinishedRequest() const
        {
            return _requestedSerial.load( std::memory_order_acquire ) != _completedSerial.load( std::memory_order_acquire ) || isPacketSlotFree() == false;
        }

        /**
         * @brief 다음에 짓는 렌더 패킷이 그린 이미지(그 게임 프레임)를 @p request 의 경로에 쓰도록 맡깁니다. 앞 요청이 아직 패킷에 실리지 않았으면 false 입니다(다음 프레임에 다시 맡긴다).
         * @details `requestFile` 은 렌더 스레드가 다음에 처리하는 프레임을 찍어 어느 게임 프레임인지 정해지지 않는다 — 이 칸은 그 프레임을 정해야 하는 쪽(자동화 `<Screenshot>` · 사진 모드)이 쓴다.
         */
        [[nodiscard]] bool requestForNextPacket( PacketScreenshotRequest request );
        /** @brief 패킷을 지을 때(엔진 게임 스레드) 맡긴 사진을 꺼냅니다. 맡긴 것이 없으면 빈 의무입니다. 처리 수는 받은 의무가 끝나거나 사라질 때 오른다. */
        [[nodiscard]] PacketScreenshotClaim takeForPacket();
        /** @brief 맡긴 패킷 사진이 없으면(다음 것을 받을 수 있으면) true 입니다. */
        [[nodiscard]] bool isPacketSlotFree() const;
        /** @brief 처리한 패킷 사진 수입니다(이 우편함이 선 뒤 누적). */
        uint32 getCompletedPacketCount() const { return _completedPacketSerial.load( std::memory_order_acquire ); }

    private:
        friend class PacketScreenshotClaim;
        /** @brief 패킷 사진 하나를 처리했다고 셉니다(쓰지 못했어도 센다). 의무(`PacketScreenshotClaim::complete`)만 부른다. */
        void reportPacketCaptureCompleted() { (void)_completedPacketSerial.fetch_add( 1, std::memory_order_acq_rel ); }
        /** @brief 요청 @p request 를 줄 끝에 넣고 표를 매겨 돌려줍니다(`requestFile` · `requestPNGBytes` 공통). */
        uint32 enqueue( ScreenshotRequest request ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 요청을 줄 끝에 넣고 그 표(0 이 아닌 수)를 돌려줍니다. 줄이 차 있으면 오류를 남기고 그 표는 곧바로 `Failed` 다.
         * @details 경로는 `AbsolutePath` 라 빈 값일 수 없다 — 빈 칸이 "요청 없음" 이라, 빈 경로를 받으면 받은 수만 올라 `hasUnfinishedRequest` 가 영영 참이었다.
         */
        FUNCTION( TestCallable )
        uint32 requestFile( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat );
        /**
         * @brief PNG 바이트로 받을 요청을 줄 끝에 넣고 그 표를 돌려줍니다(파일 요청과 같은 줄 · 같은 표). 결과는 그 표로 `takePNGBytes` 해 받는다.
         * @details @p requestName 은 로그에 남길 이름이다(결과를 가리는 열쇠는 표다). 비었으면 오류를 남기고 0(표 없음 — `findResult` 가 `Unknown`)을 돌려준다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        uint32 requestPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat );
        /** @brief 표 @p ticket 의 지금 상태입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        ScreenshotTicketState findResult( uint32 ticket ) const;
        /** @brief 바이트 요청 표 @p ticket 이 성공했으면 그 PNG 바이트를 @p outPNGBytes 로 옮기고 true 입니다(한 번만 받는다). 다른 요청의 결과는 표가 달라 읽히지 않는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool takePNGBytes( uint32 ticket, vector<uint8>& outPNGBytes );

    private:
        /** @brief 처리한 표 하나의 결과입니다. */
        struct TicketResult
        {
            bool          _bDone{ false }; ///< false 면 받았지만 아직 처리하지 않았다
            bool          _bWritten{ false };
            vector<uint8> _pngBytes; ///< 바이트 요청의 PNG(`takePNGBytes` 가 옮겨 간다)
        };

        mutable mutex                                                                    _mutex;
        deque<ScreenshotRequest> _listPending                                            SW_GUARDED_BY( _mutex );      ///< 받은 차례의 요청 줄
        KeyedRingBuffer<TicketResult, MonotonicRingKey, kResultHistoryCount> _ringResult SW_GUARDED_BY( _mutex );      ///< 표마다의 결과(표가 키다. 한 바퀴 뒤의 표가 덮으면 `find` 가 비어 있다)
        PacketScreenshotRequest _pendingPacket                                           SW_GUARDED_BY( _mutex );      ///< 경로가 비었으면 맡긴 것이 없다
        uint32 _lastTicket                                                               SW_GUARDED_BY( _mutex ){ 0 }; ///< 마지막으로 내준 표
        atomic<uint32>                                                                   _requestedSerial{ 0 };        ///< 받은 요청 수(처리 수와 견준다)
        atomic<uint32>                                                                   _completedSerial{ 0 };
        atomic<uint32>                                                                   _completedPacketSerial{ 0 };

        SW_SUBSYSTEM_SLOT( ScreenshotRequestQueueSubsystem, Optional, HostOnly );
    };
} // namespace sw
