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

        /** @brief 창이 마지막으로 알린 뒤 보는 첨부를 지키는 프레임 수입니다. */
        static constexpr uint32 kExtractedTargetFrames = 60;

        RenderTargetRegistrySubsystem()
            : _bReadbackRecorded{ SW_FALSE }
        {
        }
        ~RenderTargetRegistrySubsystem() override                                        = default;
        RenderTargetRegistrySubsystem( const RenderTargetRegistrySubsystem& )            = delete;
        RenderTargetRegistrySubsystem& operator=( const RenderTargetRegistrySubsystem& ) = delete;

        /** @brief 목록을 통째로 교체합니다(렌더 스레드). */
        void publish( vector<RenderTargetInfo> listTarget );
        /** @brief 목록을 비웁니다. 트랜지언트를 놓을 때 부릅니다. */
        void clear();

        /** @brief 목록의 사본을 반환합니다(UI 스레드). */
        void snapshot( vector<RenderTargetInfo>& outList ) const;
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
         * @brief @p texture 의 밉 @p mip 을 CPU 로 읽어 달라고 요청합니다(UI 스레드). 아직 처리하지 않은 요청은 이 요청으로 바뀝니다.
         * @return 요청 번호입니다. 결과의 `_serial` 이 이 값이면 그 요청의 결과입니다.
         */
        uint32 requestReadback( RHITextureHandle texture, uint32 mip );
        /** @brief 처리할 요청을 꺼냅니다(렌더 스레드). 없으면 false 입니다. */
        [[nodiscard]] bool takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial );
        /**
         * @brief 렌더 타깃 창이 보는 첨부 이름입니다(UI 스레드, 그 창이 그리는 프레임마다). 렌더러는 그 첨부를 그래프 밖에서 읽는 것으로 보고 쓰기를 생략하거나 버리지 않습니다.
         * @details 톤맵은 덧그릴 것이 없으면 주 출력에 바로 그린다 — 보는 창이 알리지 않으면 목록의 첨부는 한 번도 쓰지 않은 메모리다. 창이 닫히면 `kExtractedTargetFrames` 뒤에 풀린다.
         */
        void setExtractedTarget( string_view name );
        /** @brief 프레임을 시작합니다(렌더 스레드). 보는 첨부의 이름(없으면 빈 이름)을 주고, 그때까지 온 읽기 요청을 이 프레임 끝에 처리할 수 있게 합니다. */
        [[nodiscard]] hashed_string beginFrame();
        /** @brief 읽은 결과를 저장합니다(렌더 스레드). 이전 결과는 버립니다. */
        void publishReadback( RenderTargetReadback readback );
        /** @brief 마지막 결과의 번호입니다. 0 이면 아직 결과가 없습니다. */
        uint32 getReadbackSerial() const { return _readbackSerial.load( std::memory_order_acquire ); }
        /** @brief 마지막 결과를 복사해 줍니다(UI 스레드). 결과가 없으면 false 입니다. */
        [[nodiscard]] bool copyReadback( RenderTargetReadback& outReadback ) const;

    private:
        mutable mutex                        _mutex;
        vector<RenderTargetInfo> _listTarget SW_GUARDED_BY( _mutex );
        atomic<uint64>                       _generation{ 0 };

        mutable mutex                            _readbackMutex;
        RenderTargetReadback _readback           SW_GUARDED_BY( _readbackMutex );                        ///< 마지막 결과(`_readbackMutex`)
        RHITextureHandle _pendingReadbackTexture SW_GUARDED_BY( _readbackMutex ){ 0 };                   ///< 처리할 요청(0 이면 없음, `_readbackMutex`)
        uint32 _pendingReadbackMip               SW_GUARDED_BY( _readbackMutex ){ 0 };                   ///< 그 요청의 밉(`_readbackMutex`)
        uint32 _pendingReadbackSerial            SW_GUARDED_BY( _readbackMutex ){ 0 };                   ///< 그 요청의 번호(`_readbackMutex`)
        uint32 _lastRequestSerial                SW_GUARDED_BY( _readbackMutex ){ 0 };                   ///< 마지막으로 낸 요청 번호(`_readbackMutex`)
        hashed_string _extractedTarget           SW_GUARDED_BY( _readbackMutex );                        ///< 렌더 타깃 창이 보는 첨부(`_readbackMutex`)
        uint32 _extractedFrameCount              SW_GUARDED_BY( _readbackMutex ){ 0 };                   ///< 그 첨부를 더 지킬 프레임 수(`_readbackMutex`)
        uint8                                    _bReadbackRecorded : 1 SW_GUARDED_BY( _readbackMutex ); ///< 요청 뒤에 시작한 프레임이 있다 — 보는 첨부가 쓰인 뒤에만 읽는다(`_readbackMutex`)
        atomic<uint32>                           _readbackSerial{ 0 };                                   ///< 마지막 결과의 번호

        SW_SUBSYSTEM_SLOT( RenderTargetRegistrySubsystem, Optional, HostOnly );
    };
} // namespace sw
