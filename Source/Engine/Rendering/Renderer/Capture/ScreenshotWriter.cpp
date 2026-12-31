#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/ScreenshotWriter.h"

#include "Core/Path/AbsolutePath.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Renderer/Capture/IFrameCapture.h"
#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"

namespace sw
{
    namespace
    {
        struct ScreenshotWriterInternal
        {
            /** @brief Present 캡처를 켠 뒤 쓰기 전에 더 그릴 프레임 수입니다. 켠 프레임의 캡처 텍스처는 아직 비어 있을 수 있습니다. */
            static constexpr uint32 kPresentCaptureWaitFrames = 1;
            /**
             * @brief 스크린샷 우편함 서비스입니다. 렌더러를 짓지 않는 호스트(전용 서버)와 서비스 범위가 서지 않은 곳에는 없어 nullptr 입니다.
             * @details 없으면 꺼낼 요청도, 결과를 알릴 곳도 없다(요청 창구 `ScreenshotRequestQueueSubsystem::requestScreenshot` 이 요청을 오류로 알리고 버린다).
             */
            static ScreenshotRequestQueueSubsystem* findMailbox() { return engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>(); }

            /**
             * @brief 사진 한 장의 파일 쓰기입니다. 렌더 스레드가 GPU 에서 읽어 만들고, 워커가 RGBA 로 풀어 쓴 뒤 우편함에 알린다.
             * @details 패킷 사진(`_packetScreenshot` 이 찼다 — 끝 알림은 그 의무가 한다)과 실행 중 요청(개발 명령 · 편집기 버튼 · 시작 인자 사진 — `reportCompleted`)이 같은 모양이다.
             */
            struct ScreenshotFileWrite
            {
                AbsolutePath                     _path;     ///< 쓸 파일. 바이트 요청이면 비었다
                string                           _name;     ///< 로그에 남길 이름(`ScreenshotRequest::_name`)
                vector<uint8>                    _bytes;    ///< GPU 에서 읽은 그대로의 바이트
                RHITextureMipSpan                _layout{}; ///< `_pData` 는 비운다 - 워커는 `_bytes` 로 읽는다
                RHIFormat                        _format{ RHIFormat::R8G8B8A8_UNORM };
                ScreenshotRequestQueueSubsystem* _pMailbox{ nullptr };              ///< 다 쓰면 알린다 - 엔진 종료는 모듈을 내리기 전에 엔진 태스크를 모두 기다린다
                shared_ptr<atomic<uint32>>       _pInFlight;                        ///< 실행 중 요청: 쓰는 중인 수(0 이 될 때까지 다음 요청을 꺼내지 않는다)
                PacketScreenshotClaim            _packetScreenshot;                 ///< 패킷 사진의 끝 알림 의무(잡이 버려져도 사라질 때 "쓰지 못함" 으로 알린다)
                uint32                           _ticket{ 0 };                      ///< 실행 중 요청의 표(`ScreenshotRequestQueueSubsystem::requestFile` · `requestPNGBytes`)
                ScreenshotOutput                 _output{ ScreenshotOutput::File }; ///< 실행 중 요청: PNG 바이트면 파일을 쓰지 않는다
            };

            /** @brief 바이트 요청의 PNG 를 만들어 우편함에 둔다(`requestScreenshotPNGBytes`). 풀지 못하면 실패로 알린다. */
            static void encodeRequestedPNGBytes( const ScreenshotFileWrite& write )
            {
                vector<uint8> rgbaBytes;
                vector<uint8> pngBytes;
                const bool    bUnpacked = RenderTargetImageFile::unpackRGBA8( write._bytes, write._layout, write._format, rgbaBytes );
                if ( bUnpacked )
                    ImageFileWriter::encodePNGRGBA8( rgbaBytes, write._layout._width, write._layout._height, pngBytes );
                const bool bEncoded = bUnpacked && pngBytes.empty() == false;
                if ( bEncoded == false )
                    SW_LOG_WARNING_ID( "Screenshot.BytesNotEncoded", "Screenshot byte request '%#' was not encoded", write._name.c_str() );
                if ( write._pMailbox != nullptr )
                    write._pMailbox->reportCompleted( write._ticket, bEncoded, std::move( pngBytes ) );
            }

            /** @brief 워커 잡 본문입니다. 풀어 쓰고(실패는 쓰는 쪽이 경로와 함께 Error 로 남긴다) 처리했음을 알린다 - 기다리는 쪽은 처리 수로 끝을 알고, 그때 파일은 다 써졌다. */
            static void runScreenshotFileWrite( const TaskArgs& args )
            {
                const shared_ptr<ScreenshotFileWrite> pWrite = args.get<shared_ptr<ScreenshotFileWrite>>( 0 );
                ScreenshotFileWrite&                  write  = *pWrite;
                if ( write._output == ScreenshotOutput::PNGBytes )
                {
                    encodeRequestedPNGBytes( write );
                    --*write._pInFlight;
                    return;
                }
                const bool bWritten = RenderTargetImageFile::writeImageFile( write._bytes, write._layout, write._format, write._path );
                if ( write._packetScreenshot.empty() == false )
                {
                    write._packetScreenshot.complete( bWritten );
                    return;
                }
                if ( bWritten )
                    SW_LOG_INFO_ID( "Screenshot.Saved", "Screenshot saved: %#", write._path.c_str() );
                else
                    SW_LOG_WARNING_ID( "Screenshot.NotWritten", "Screenshot was not written: %#", write._path.c_str() );
                if ( write._pMailbox != nullptr )
                    write._pMailbox->reportCompleted( write._ticket, bWritten );
                --*write._pInFlight;
            }

            /** @brief 사진 한 장의 쓰기를 워커 잡 @p pTaskName 으로 내고 @p inoutTaskGroup 에 넣습니다(패킷 사진 · 실행 중 요청). */
            static void submitWrite( TaskGroupHandle& inoutTaskGroup, const utf8* pTaskName, const shared_ptr<ScreenshotFileWrite>& pWrite )
            {
                (void)engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().launchBackground( inoutTaskGroup, pTaskName, SW_DELEGATE_FUNCTION( TaskArgsDelegate, runScreenshotFileWrite ), TaskArgs::make( pWrite ) );
            }

            /**
             * @brief 화면에 나간 이미지(Present 캡처)를 GPU 에서 읽은 그대로 @p inoutWrite 의 바이트 · 배치 · 형식에 받습니다. 캡처가 없으면 이름과 함께 오류를 남기고 false 입니다.
             * @details RGBA 로 풀고 쓰는 일은 워커가 한다(`runScreenshotFileWrite`). Present 캡처는 `constant::render::kBackBufferFormat` 이다.
             *          @p bFromBackBuffer 면 Present 캡처 대신 표시 앞에 뜬 스왑체인 이미지 사본(`IFrameCapture::recordBackBufferCopy`)을 읽는다. HDR 백버퍼면 그 형식이다.
             */
            [[nodiscard]] static bool readPresentedBytes( const IFrameCapture* pCapture, bool bFromBackBuffer, ScreenshotFileWrite& inoutWrite )
            {
                inoutWrite._format = constant::render::kBackBufferFormat;
                if ( bFromBackBuffer )
                {
                    if ( pCapture != nullptr && pCapture->readbackBackBuffer( inoutWrite._bytes, inoutWrite._layout, inoutWrite._format ) )
                        return true;
                    SW_LOG_ERROR_ID( "Screenshot.NoBackBufferCopy", "Screenshot '%#': this frame has no swap chain image copy to read", inoutWrite._name ); // 개발 변수 이름은 런타임 글에 적지 않는다(배포 바이너리 검사 NoTestVariables)
                    return false;
                }
                if ( pCapture != nullptr && pCapture->readbackPresentCapture( inoutWrite._bytes, inoutWrite._layout ) )
                    return true;
                SW_LOG_ERROR_ID( "Screenshot.NoPresentCapture", "Screenshot '%#': this frame has no Present capture to read", inoutWrite._name );
                return false;
            }
        };
    } // namespace

    ScreenshotWriter::ScreenshotWriter()
        : _bScenarioCaptureEnabled{ false }
        , _requestWaitFrames{ 0 }
        , _request{}
        , _pInFlightWriteCount{ make_shared<atomic<uint32>>( 0u ) }
        , _writeTaskGroup{}
    {
    }

    ScreenshotWriter::~ScreenshotWriter()
    {
        // 작업 시스템이 먼저 내려갔으면 그 종료가 태스크를 모두 기다렸다.
        TaskSubsystem* const pTaskManager = _writeTaskGroup.isValid() ? engine::EngineScopeUtil::findSubsystem<TaskSubsystem>() : nullptr;
        if ( pTaskManager != nullptr )
            pTaskManager->waitTaskGroup( _writeTaskGroup, "ScreenshotWriter::~ScreenshotWriter" );
    }

    void ScreenshotWriter::beginFrame( IFrameCapture* pCapture, bool bPacketScreenshot )
    {
        takeRequest();
        if ( pCapture == nullptr )
            return;
        const bool bRequestedPresent = _request._ticket != 0 && _request._texture == nullptr;
        pCapture->setPresentCaptureEnabled( isScenarioCaptureEnabled() || bRequestedPresent || bPacketScreenshot );
    }

    void ScreenshotWriter::takeRequest()
    {
        // 앞 요청을 워커가 쓰는 중이면 꺼내지 않는다 - 표의 결과가 요청 순서대로 나오게(끝 차단 `hasUnfinishedRequest` 가 받은 수와 처리 수를 견준다).
        if ( _request._ticket != 0 || _pInFlightWriteCount->load() > 0 )
            return;
        ScreenshotRequestQueueSubsystem* const pMailbox = ScreenshotWriterInternal::findMailbox();
        ScreenshotRequest                      request;
        if ( pMailbox == nullptr || pMailbox->take( request ) == false )
            return;
        _request = std::move( request );
        // 렌더 타깃은 이번 프레임에 그려지므로 기다리지 않는다. Present 캡처는 켠 뒤 한 프레임을 더 그린다.
        _requestWaitFrames = _request._texture == nullptr ? ScreenshotWriterInternal::kPresentCaptureWaitFrames : 0;
    }

    void ScreenshotWriter::writePacketScreenshot( const IFrameCapture* pCapture, PacketScreenshotClaim& screenshot, bool bGraphDrew, bool bFromBackBuffer )
    {
        if ( screenshot.empty() || bGraphDrew == false )
            return;
        const shared_ptr<ScreenshotWriterInternal::ScreenshotFileWrite> pWrite = make_shared<ScreenshotWriterInternal::ScreenshotFileWrite>();
        pWrite->_path                                                          = screenshot.getPath();
        pWrite->_name                                                          = screenshot.getPath().str();
        if ( ScreenshotWriterInternal::readPresentedBytes( pCapture, bFromBackBuffer, *pWrite ) == false )
            return;
        pWrite->_layout._pData    = nullptr;
        pWrite->_packetScreenshot = std::move( screenshot );
        ScreenshotWriterInternal::submitWrite( _writeTaskGroup, "PacketScreenshotWrite", pWrite );
    }

    void ScreenshotWriter::writeRequestedScreenshot( const IFrameCapture* pCapture, bool bGraphDrew )
    {
        if ( _request._ticket == 0 )
            return;
        if ( _requestWaitFrames > 0 )
        {
            --_requestWaitFrames;
            return;
        }

        // 끝 알림(`reportCompleted`)은 워커가 다 쓴 뒤 한다.
        const ScreenshotRequest request                                        = std::move( _request );
        _request                                                               = ScreenshotRequest{};
        const shared_ptr<ScreenshotWriterInternal::ScreenshotFileWrite> pWrite = make_shared<ScreenshotWriterInternal::ScreenshotFileWrite>();
        pWrite->_path                                                          = request._path;
        pWrite->_name                                                          = request._name;
        pWrite->_pMailbox                                                      = ScreenshotWriterInternal::findMailbox();
        pWrite->_pInFlight                                                     = _pInFlightWriteCount;
        pWrite->_ticket                                                        = request._ticket;
        pWrite->_output                                                        = request._output;
        pWrite->_format                                                        = request._format;
        // 그리지 않은 프레임의 Present 캡처는 지난 그림이라 읽지 않는다. 캡처가 없으면(배포 · 전용 서버) 렌더 타깃 사진도 "쓰지 못함" 으로 끝난다.
        const bool bRead       = request._texture == nullptr ? bGraphDrew && ScreenshotWriterInternal::readPresentedBytes( pCapture, false, *pWrite )
                                                             : pCapture != nullptr && pCapture->readbackTexture( request._texture, pWrite->_bytes, pWrite->_layout );
        pWrite->_layout._pData = nullptr;
        if ( bRead )
        {
            (void)_pInFlightWriteCount->fetch_add( 1 ); // 제출 전에 센다 - 다음 프레임의 `takeRequest` 가 쓰는 중임을 놓치지 않는다
            ScreenshotWriterInternal::submitWrite( _writeTaskGroup, "RequestedScreenshotWrite", pWrite );
            return;
        }
        SW_LOG_WARNING_ID( "Screenshot.NotWritten", "Screenshot was not written: %#", pWrite->_name.c_str() );
        if ( pWrite->_pMailbox == nullptr )
            return; // 우편함이 먼저 내려갔으면 알릴 곳이 없다
        pWrite->_pMailbox->reportCompleted( pWrite->_ticket, false );
    }
} // namespace sw
