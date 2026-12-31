/**
 * @file RenderTargetRegistrySubsystem.h
 * @brief 프레임 렌더 타깃(트랜지언트 첨부) 목록을 UI 가 볼 수 있게 공개합니다.
 *
 * [왜 필요한가]
 * 렌더 타깃은 `FrameRenderer` 안의 private 맵이고, 에디터는 그 인스턴스를 쥘 방법이 없습니다.
 * 이 레지스트리 없이 "지금 G버퍼에 뭐가 들어 있나" 를 보려면 `-gv_screenshotAttachment` 로 **프로세스를 다시
 * 띄워** PPM 을 찍어야 하고, 한 장 볼 때마다 앱을 새로 켜야 합니다.
 *
 * [무엇을 지키는가]
 * 목록은 렌더 스레드가 쓰고 UI 스레드가 읽습니다. 그래서 스냅샷을 복사해 줍니다. 포인터나 참조를
 * 넘기면 읽는 도중에 트랜지언트가 재생성될 수 있습니다(창 크기가 바뀌면 모두 다시 만들어집니다).
 * 텍스처 핸들 자체는 값이므로 복사해도 안전하고, 죽은 핸들은 RHI 가 generation 으로 거릅니다.
 *
 * [수명]
 * 엔진 서비스 범위가 소유하고 `engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>()` 로 조회합니다. 싱글턴으로 두면 수명이
 * 아무에게도 속하지 않아 종료 순서를 정할 수 없습니다. 렌더러는 이 형식을 모르고 `IRenderFrameValidator` · `IRenderFrameSink` 로만 닿습니다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    /**
     * @class RenderTargetRegistrySubsystem
     * @brief 이번 프레임 구성의 렌더 타깃 목록을 담아 두고 스냅샷으로 반환합니다.
     * @note 매 프레임 갱신하지 않습니다. 트랜지언트는 구성이 바뀔 때만 다시 만들어지므로
     *       그때 한 번 공개하면 됩니다. 세대 번호로 "목록이 바뀌었나" 를 알 수 있습니다.
     */
    class SW_DEV_TOOLS_API RenderTargetRegistrySubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. 초기화하거나 종료할 것이 없고, 수명만 컬렉션이 정합니다. 서비스 범위는 엔진 범위보다 먼저 생성되고 나중에 사라집니다. */
        SW_SUBSYSTEM_NAME( "RenderTargetRegistrySubsystem", MemoryTag::RenderCPU );

        /** @brief 창이 마지막으로 알린 뒤 보는 첨부 · 패스와 찾아가지 않은 읽기 결과를 지키는 프레임 수입니다. */
        static constexpr uint32 kExtractedTargetFrames = 60;

        /** @struct FrameRequest @brief 창이 이 프레임의 렌더러에 시키는 것입니다(`beginFrame`). 없으면 빈 이름입니다. */
        struct FrameRequest
        {
            hashed_string _extractedTarget; ///< 버리지 않을 첨부
            hashed_string _capturedPass;    ///< 직후 출력을 사본으로 뜰 뷰 패스
        };

        /** @struct CaptureName @brief 패스 사본의 이름 `<첨부>@<패스>` 입니다(`GBufferNormal@GBuffer`). 글은 빌린다. */
        struct SW_DEV_TOOLS_API CaptureName
        {
            static constexpr string_view kStencil = "Stencil"; ///< 깊이 첨부의 스텐실 사본(텍셀 값 / 255)

            string_view _attachment;
            string_view _pass; ///< 사본이 아닌 이름이면 비어 있다

            [[nodiscard]] string             makeText() const;
            [[nodiscard]] static CaptureName parse( string_view name );
        };

        RenderTargetRegistrySubsystem()                                                  = default;
        ~RenderTargetRegistrySubsystem() override                                        = default;
        RenderTargetRegistrySubsystem( const RenderTargetRegistrySubsystem& )            = delete;
        RenderTargetRegistrySubsystem& operator=( const RenderTargetRegistrySubsystem& ) = delete;

        /** @brief 목록을 통째로 교체합니다(렌더 스레드). @p listPass 는 컬러 출력이 있는 뷰 패스의 이름(파이프라인 순서)입니다. */
        void publish( vector<RenderTargetInfo> listTarget, vector<string> listPass = {} );
        /** @brief 고른 패스의 직후 사본 목록을 교체합니다(렌더 스레드). 사본을 다시 만들거나 놓기 앞에는 빈 목록을 준다. */
        void publishCaptures( vector<RenderTargetInfo> listCapture );
        /** @brief 첨부 목록을 비웁니다. 트랜지언트를 놓을 때 부릅니다. 패스 사본은 따로 산다(`publishCaptures`). */
        void clear();

        /** @brief 첨부 목록 뒤에 패스 사본을 이은 목록의 사본을 반환합니다(UI 스레드). */
        void snapshot( vector<RenderTargetInfo>& outList ) const;
        /** @brief 패스 사본을 뜰 수 있는 패스 이름의 사본을 반환합니다(UI 스레드). */
        void snapshotPasses( vector<string>& outList ) const;
        /** @brief 목록이 바뀔 때마다 증가하는 번호입니다. 값이 같으면 다시 읽을 이유가 없습니다. */
        uint64 getGeneration() const { return _generation.load( std::memory_order_acquire ); }
        /**
         * @brief @p texture 가 지금 공개된 목록에 있으면 true 입니다.
         * @details UI 가 요청한 뒤 창 크기가 바뀌어 트랜지언트가 다시 만들어지면 요청의 핸들은 죽은 핸들이 된다. 놓기 전에 목록을 먼저 비우기 때문이다.
         *          렌더 스레드는 읽기 전에 이 함수로 죽은 핸들을 걸러, 죽은 핸들을 RHI 오류로 읽지 않는다. 트랜지언트를 놓는 것도 렌더 스레드이므로 확인과 읽기 사이에 바뀌지 않는다.
         */
        bool isPublished( RHITextureHandle texture ) const;

        // ------------------------------------------------------------------------------
        // CPU 읽기: UI 가 요청하고 렌더 스레드가 프레임 끝(endFrame 뒤)에 읽어 둔다
        // ------------------------------------------------------------------------------
        /**
         * @brief @p texture 의 밉 @p mip 을 CPU 로 읽어 달라고 요청합니다(UI 스레드). 요청은 온 차례대로 처리합니다.
         * @return 요청 번호입니다. 그 번호로 결과를 찾아갑니다(`takeReadback`).
         */
        uint32 requestReadback( RHITextureHandle texture, uint32 mip );
        /** @brief 처리할 요청 하나를 온 차례대로 꺼냅니다(렌더 스레드). 요청 뒤에 시작한 프레임이 없으면 false 입니다 — 보는 첨부가 쓰인 뒤에만 읽는다. */
        [[nodiscard]] bool takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial );
        /**
         * @brief 렌더 타깃 창이 보는 첨부 이름입니다(UI 스레드, 그 창이 그리는 프레임마다). 렌더러는 그 첨부를 그래프 밖에서 읽는 것으로 보고 쓰기를 생략하거나 버리지 않습니다.
         * @details 톤맵은 덧그릴 것이 없으면 주 출력에 바로 그린다 — 보는 창이 알리지 않으면 목록의 첨부는 한 번도 쓰지 않은 메모리다. 창이 닫히면 `kExtractedTargetFrames` 뒤에 풀린다.
         */
        void setExtractedTarget( string_view name );
        /** @brief 창이 보는 뷰 패스의 이름입니다(UI 스레드, 보는 프레임마다). 렌더러가 그 패스 직후의 출력을 사본으로 떠 `<첨부>@<패스>` 로 목록에 싣습니다. 알리기를 멈추면 `kExtractedTargetFrames` 뒤에 풀린다. */
        void setCapturedPass( string_view name );
        /** @brief 지금 어느 창이든 보고 있는 패스의 이름입니다(UI 스레드). 없으면 빈 글입니다. 사본은 한 패스뿐이라 창들이 같은 패스를 본다. */
        [[nodiscard]] string getCapturedPass() const;
        /** @brief 프레임을 시작합니다(렌더 스레드). 창이 시킨 것을 주고, 그때까지 온 읽기 요청을 이 프레임 끝에 처리할 수 있게 합니다. */
        [[nodiscard]] FrameRequest beginFrame();
        /** @brief 읽은 결과를 저장합니다(렌더 스레드). 요청한 쪽이 `kExtractedTargetFrames` 안에 찾아가지 않으면 버립니다. */
        void publishReadback( RenderTargetReadback readback );
        /**
         * @brief 요청 @p serial 의 결과를 꺼냅니다(UI 스레드).
         * @return `Pending` 이면 아직 읽지 않았고, `Ready` 면 @p outReadback 에 옮겼고, `Failed` 면 그 번호의 요청이 없습니다(늦게 찾아가 버렸다 — 다시 요청한다).
         */
        [[nodiscard]] AsyncLoadState takeReadback( uint32 serial, RenderTargetReadback& outReadback );

    private:
        /** @struct WatchedName @brief 창이 프레임마다 다시 알리는 이름입니다. 알리기를 멈추면 남은 프레임 뒤에 빈 이름이 된다. */
        struct WatchedName
        {
            hashed_string _name;
            uint32        _frameCount{ 0 }; ///< 더 지킬 프레임 수

            void          watch( string_view name );
            hashed_string consumeFrame();
        };

        /** @struct ReadbackRequest @brief 끝나지 않은 읽기 요청 하나입니다. */
        struct ReadbackRequest
        {
            RHITextureHandle _texture{ 0 };
            uint32           _mip{ 0 };
            uint32           _serial{ 0 };
            uint8            _bRecorded{ SW_FALSE }; ///< 요청 뒤에 시작한 프레임이 있다
            uint8            _bTaken{ SW_FALSE };    ///< 렌더 스레드가 읽는 중이다
        };

        /** @struct ReadbackResult @brief 찾아가기를 기다리는 결과입니다. */
        struct ReadbackResult
        {
            RenderTargetReadback _readback{};
            uint32               _frameCount{ 0 }; ///< 더 지킬 프레임 수
        };

        mutable mutex                         _mutex;
        vector<RenderTargetInfo> _listTarget  SW_GUARDED_BY( _mutex );
        vector<RenderTargetInfo> _listCapture SW_GUARDED_BY( _mutex ); ///< 고른 패스의 직후 사본(`<첨부>@<패스>`)
        vector<string> _listPass              SW_GUARDED_BY( _mutex ); ///< 컬러 출력이 있는 뷰 패스(파이프라인 순서)
        atomic<uint64>                        _generation{ 0 };

        static constexpr utf8 kCaptureSeparator = '@';

        mutable mutex                        _requestMutex;
        vector<ReadbackRequest> _listRequest SW_GUARDED_BY( _requestMutex );      ///< 온 차례대로
        vector<ReadbackResult> _listResult   SW_GUARDED_BY( _requestMutex );      ///< 요청한 쪽이 꺼내 간다. 창이 둘이어도 서로의 결과를 덮지 않는다
        uint32 _lastRequestSerial            SW_GUARDED_BY( _requestMutex ){ 0 }; ///< 마지막으로 낸 요청 번호
        WatchedName _extractedTarget         SW_GUARDED_BY( _requestMutex );      ///< 렌더 타깃 창이 보는 첨부
        WatchedName _capturedPass            SW_GUARDED_BY( _requestMutex );      ///< 직후 사본을 뜰 패스

        SW_SUBSYSTEM_SLOT( RenderTargetRegistrySubsystem, Optional, HostOnly );
    };
} // namespace sw
