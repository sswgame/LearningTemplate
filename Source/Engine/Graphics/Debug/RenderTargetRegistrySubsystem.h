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
 * `Engine` 이 소유하고 `engine::findSubsystem<RenderTargetRegistrySubsystem>()` 로 조회합니다. `FrameProfilerSubsystem` 와 같은
 * 방식입니다. 싱글턴으로 두면 수명이 아무에게도 속하지 않아 종료 순서를 정할 수 없습니다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Graphics/RHI/RHIHandles.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    /**
     * @struct RenderTargetInfo
     * @brief 렌더 타깃 하나의 표시용 정보입니다. 값으로만 이루어져 스레드 사이 복사가 안전합니다.
     */
    struct RenderTargetInfo
    {
        string           _name;         ///< 파이프라인 XML 의 첨부 이름(검색 키이기도 합니다)
        RHITextureHandle _texture{ 0 }; ///< RHI 텍스처 핸들(generation 이 들어 있어 죽은 핸들은 걸러집니다)
        uint32           _width{ 0 };
        uint32           _height{ 0 };
        RHIFormat        _format{ RHIFormat::R8G8B8A8_UNORM };
        uint32           _mipCount{ 1 }; ///< 밉 수(렌더 타깃 창이 밉을 골라 읽는다 — 1 이면 고르기가 없다)
        /** @brief 이 첨부에 쓰는 패스(파이프라인 순서, 깊이로 붙인 패스는 `이름 (depth)`)입니다. 그래픽 문제의 원인을 거슬러 찾는다. */
        vector<string> _listProducer;
        /** @brief 이 첨부를 읽는 패스(파이프라인 순서)입니다. */
        vector<string>  _listConsumer;
        optional<int32> _firstPass;              ///< 이 첨부가 처음 쓰이는 패스 번호(파이프라인 순서 — 수명의 시작, 쓰이지 않으면 비어 있다)
        optional<int32> _lastPass;               ///< 마지막으로 쓰이는 패스 번호(수명의 끝)
        uint8           _bDepth{ SW_FALSE };     ///< 깊이 첨부면 1입니다. 미리보기가 색으로 나오지 않습니다
        uint8           _bPresented{ SW_FALSE }; ///< 화면에 나가는 첨부면 1입니다(Present 패스의 입력)
    };
} // namespace sw

namespace sw
{
    /**
     * @struct RenderTargetReadback
     * @brief 렌더 타깃 하나를 CPU 로 읽은 결과입니다(에디터 렌더 타깃 창의 채널 보기, 깊이 보기, 픽셀 값에 씁니다).
     * @details 바이트 배치는 `RHITransferUtil::readbackTexture2DAndWait` 그대로입니다. 깊이는 `kRHIDepthReadbackFormat`(0..1 float32)입니다.
     */
    struct SW_API RenderTargetReadback
    {
        vector<uint8>     _byte;                   ///< `_mip` 밉 첫 면의 픽셀(행 사이에 빈틈이 없습니다)
        RHITextureMipSpan _layout{};               ///< 크기와 행 바이트
        RHITextureHandle  _texture{ 0 };           ///< 읽은 텍스처
        uint32            _mip{ 0 };               ///< 읽은 밉
        uint32            _serial{ 0 };            ///< 요청 번호(`requestReadback` 이 돌려준 값)
        uint8             _bSucceeded{ SW_FALSE }; ///< 읽기에 성공했으면 1

        // 픽셀 풀기 — 에디터 렌더 타깃 창의 픽셀 값과 `gpu.inspect` 가 같은 함수를 쓴다.
        /** @brief CPU 로 읽은 값을 풀 수 있는 포맷이면 true 입니다. 블록 압축과 Unknown 은 해당하지 않습니다. 깊이는 항상 true 입니다. */
        [[nodiscard]] static bool isDecodableFormat( RHIFormat format, bool bDepth );
        /** @brief 포맷이 가진 채널 수를 반환합니다. 깊이는 1 입니다. 픽셀 값 행에 몇 개를 적을지 정합니다. */
        [[nodiscard]] static uint32 getChannelCount( RHIFormat format, bool bDepth );

        /**
         * @brief 픽셀 (@p x, @p y) 의 값을 float4 로 풉니다. 없는 채널은 0, 없는 알파는 1 입니다.
         * @return 포맷을 풀 수 없거나 좌표나 바이트가 범위 밖이면 false 입니다.
         */
        [[nodiscard]] static bool readPixel( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, uint32 x, uint32 y,
                                             float4& outValue );
    };
} // namespace sw

namespace sw
{
    /**
     * @class RenderTargetRegistrySubsystem
     * @brief 이번 프레임 구성의 렌더 타깃 목록을 담아 두고 스냅샷으로 반환합니다.
     * @note 매 프레임 갱신하지 않습니다. 트랜지언트는 구성이 바뀔 때만 다시 만들어지므로
     *       그때 한 번 공개하면 됩니다. 세대 번호로 "목록이 바뀌었나" 를 알 수 있습니다.
     */
    class SW_API RenderTargetRegistrySubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. 초기화하거나 종료할 것이 없고, 수명만 컬렉션이 정합니다. 서비스 범위는 엔진 범위보다 먼저 생성되고 나중에 사라집니다. */
        static constexpr const utf8* kSubsystemName = "RenderTargetRegistrySubsystem";

        SubsystemInitResult        initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                       shutdownSubsystem() override {}
        const utf8*                getSubsystemName() const override { return kSubsystemName; }
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::RenderCPU;

        RenderTargetRegistrySubsystem()                                                  = default;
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
        RenderTargetReadback _readback           SW_GUARDED_BY( _readbackMutex );      ///< 마지막 결과(`_readbackMutex`)
        RHITextureHandle _pendingReadbackTexture SW_GUARDED_BY( _readbackMutex ){ 0 }; ///< 처리할 요청(0 이면 없음, `_readbackMutex`)
        uint32 _pendingReadbackMip               SW_GUARDED_BY( _readbackMutex ){ 0 }; ///< 그 요청의 밉(`_readbackMutex`)
        uint32 _pendingReadbackSerial            SW_GUARDED_BY( _readbackMutex ){ 0 }; ///< 그 요청의 번호(`_readbackMutex`)
        uint32 _lastRequestSerial                SW_GUARDED_BY( _readbackMutex ){ 0 }; ///< 마지막으로 낸 요청 번호(`_readbackMutex`)
        atomic<uint32>                           _readbackSerial{ 0 };                 ///< 마지막 결과의 번호

        SW_SUBSYSTEM_SLOT( RenderTargetRegistrySubsystem, Optional );
    };
} // namespace sw
