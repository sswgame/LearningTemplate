#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHI.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/atomic.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/IRenderSurface.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "sw/config/CookContract.gen.h"

namespace sw
{
    namespace
    {
        struct RHIInternal
        {
            /** @brief `RHITextureDesc::operator==` 가 견주는 칸들의 크기입니다. 칸을 더하면 이 값과 달라져 비교를 고치라고 컴파일이 멈춘다. */
            static constexpr size_t kComparedTextureDescBytes = 64;
        };
    } // namespace

    // EngineConfig 로드 실패 시에도 WindowSettings::_defaultRHI(cpp 기본값)와 같은 백엔드로 기동하도록 맞춥니다.
    // 이 플랫폼에서 쓸 수 없으면 RHI::initialize 가 경고(RHI.ConfiguredBackendUnavailable)를 남기고 RHIAvailability::getPlatformDefaultBackend() 로 내려간다.
    SW_GLOBAL_VARIABLE( RHIBackend, gv_rhiBackend, RHIBackend::SW_RHI_BACKEND_DEFAULT, "Current RHI Backend" );

    RHIPipelineStateDesc::RHIPipelineStateDesc() noexcept
        : _vertexShaderPath{}
        , _vertexEntryPoint{}
        , _pixelShaderPath{}
        , _pixelEntryPoint{}
        , _computeShaderPath{}
        , _computeEntryPoint{}
        , _geometryEntryPoint{}
        , _hullEntryPoint{}
        , _domainEntryPoint{}
        , _listShaderDefine{}
        , _topology{ RHIPrimitiveTopology::TriangleList }
        , _numRenderTargets{ 1 }
        , _sampleCount{ 1 }
        , _arrRTVFormat{}
        , _depthStencilFormat{ RHIFormat::D24_UNORM_S8_UINT }
        , _renderState{}
        , _meshVertexFormat{ MeshVertexFormat::Packed }
    {
        // 렌더 상태의 기본값은 패스의 일반적인 값이다. 코드가 짓는 PSO(풀스크린 · UI)는 컬링도 깊이도 없이 시작한다.
        _renderState._cullMode         = CullMode::None;
        _renderState._bEnableDepthTest = SW_FALSE;
        for ( uint32 attachmentIndex = 0; attachmentIndex < kMaxColorAttachments; ++attachmentIndex )
        {
            _arrRTVFormat[attachmentIndex] = RHIFormat::R8G8B8A8_UNORM;
        }
    }

    RHIPipelineStateDesc RHIPipelineStateDesc::makeFullScreen( const string& shaderPath, RHIFormat targetFormat, uint32 targetCount )
    {
        SW_ASSERT( 1 <= targetCount && targetCount <= kMaxColorAttachments );
        RHIPipelineStateDesc desc{};
        desc.setVertexPixelShader( shaderPath );
        desc._numRenderTargets = targetCount;
        for ( uint32 attachmentIndex = 0; attachmentIndex < targetCount; ++attachmentIndex )
        {
            desc._arrRTVFormat[attachmentIndex] = targetFormat;
        }
        desc._depthStencilFormat             = RHIFormat::Unknown;
        desc._renderState._bEnableDepthWrite = SW_FALSE;
        return desc;
    }

    void RHIPipelineStateDesc::setVertexPixelShader( const string& shaderPath )
    {
        _vertexShaderPath = shaderPath;
        _pixelShaderPath  = shaderPath;
        _vertexEntryPoint = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
        _pixelEntryPoint  = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
    }

    uint64 RHIPipelineStateDesc::computeHash() const noexcept
    {
        uint64 hash = Hash::compute<HashAlgorithm::Local>( _vertexShaderPath, _vertexEntryPoint, _pixelShaderPath, _pixelEntryPoint, _computeShaderPath, _computeEntryPoint, _geometryEntryPoint, _hullEntryPoint, _domainEntryPoint );
        for ( const string& define : _listShaderDefine )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute( define, TextCase::Exact ) );
        }
        hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute<HashAlgorithm::Local>( _topology, _numRenderTargets, _sampleCount, _depthStencilFormat, _renderState.computeHash(), _meshVertexFormat ) );
        for ( uint32 targetIndex = 0; targetIndex < _numRenderTargets && targetIndex < kMaxColorAttachments; ++targetIndex )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, static_cast<uint64>( _arrRTVFormat[targetIndex] ) );
        }
        return hash;
    }

    bool RHITextureMipSpan::computeLayout( RHIFormat format, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan )
    {
        return tryComputeBlockLayout( RHIFormatInfo::getBlockInfo( format ), width, height, mip, outSpan );
    }

    bool RHITextureMipSpan::tryComputeBlockLayout( const RHIFormatBlockInfo& block, uint32 width, uint32 height, uint32 mip, RHITextureMipSpan& outSpan )
    {
        const bool bInvalidBlockLayout = block._blockBytes == 0 || width == 0 || height == 0;
        if ( bInvalidBlockLayout )
            return false;
        const uint32 mipWidth  = MathUtil::getMipExtent( width, mip );
        const uint32 mipHeight = MathUtil::getMipExtent( height, mip );
        uint64       rowBytes  = 0;
        uint64       sizeBytes = 0;
        const bool   bFits     = ByteReader::tryMultiplyCounts( { MathUtil::divideAndRoundUp( mipWidth, block._blockWidth ), block._blockBytes }, rowBytes ) &&
                                 ByteReader::tryMultiplyCounts( { rowBytes, MathUtil::divideAndRoundUp( mipHeight, block._blockHeight ) }, sizeBytes ) && sizeBytes <= std::numeric_limits<uint32>::max();
        if ( bFits == false )
            return false;
        outSpan._pData       = nullptr;
        outSpan._offsetBytes = 0;
        outSpan._rowBytes    = static_cast<uint32>( rowBytes );
        outSpan._sizeBytes   = static_cast<uint32>( sizeBytes );
        outSpan._width       = mipWidth;
        outSpan._height      = mipHeight;
        outSpan._mip         = mip;
        return true;
    }

    RHITextureDesc::RHITextureDesc() noexcept
        : _clearColor{ 0.0f, 0.0f, 0.0f, 0.0f }
        , _width{ 1 }
        , _height{ 1 }
        , _arraySize{ 1 }
        , _mipLevels{ 1 }
        , _format{ RHIFormat::R8G8B8A8_UNORM }
        , _clearDepth{ 1.0f }
        , _clearStencil{ 0 }
        , _bIsRenderTarget{ SW_FALSE }
        , _bIsDepthStencil{ SW_FALSE }
        , _bIsShaderResource{ SW_TRUE }
        , _bIsUnorderedAccess{ SW_FALSE }
        , _bIsTransient{ SW_FALSE }
        , _bIsMemoryless{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _dimension{ RHITextureDimension::Texture2D }
        , _sampleCount{ 1 }
        , _placement{}
    {
    }

    RHITextureDesc RHITextureDesc::makeColorTarget( uint32 width, uint32 height, RHIFormat format ) noexcept
    {
        RHITextureDesc desc{};
        desc._width             = width;
        desc._height            = height;
        desc._format            = format;
        desc._bIsRenderTarget   = SW_TRUE;
        desc._bIsShaderResource = SW_TRUE;
        return desc;
    }

    RHITextureInfo RHITextureInfo::fromDesc( const RHITextureDesc& desc )
    {
        const bool     bDepth = desc._bIsDepthStencil != SW_FALSE;
        RHITextureInfo info{};
        info._format           = bDepth ? constant::render::kDepthStencilFormat : desc._format;
        info._width            = desc._width;
        info._height           = desc._height;
        info._mipLevels        = desc._mipLevels;
        info._arraySize        = desc._arraySize;
        info._dimension        = desc._dimension;
        info._sampleCount      = desc._sampleCount;
        info._bRenderTarget    = desc._bIsRenderTarget != SW_FALSE && bDepth == false ? SW_TRUE : SW_FALSE;
        info._bDepthStencil    = desc._bIsDepthStencil;
        info._bShaderResource  = desc._bIsShaderResource;
        info._bUnorderedAccess = desc._bIsUnorderedAccess;
        return info;
    }

    static_assert( sizeof( RHITextureDesc ) == RHIInternal::kComparedTextureDescBytes, "a field was added to RHITextureDesc; compare it in RHITextureDesc::operator==" );
    bool RHITextureDesc::operator==( const RHITextureDesc& other ) const noexcept
    {
        return _clearColor == other._clearColor && _width == other._width && _height == other._height && _arraySize == other._arraySize && _mipLevels == other._mipLevels && _format == other._format && _clearDepth == other._clearDepth && _clearStencil == other._clearStencil && _bIsRenderTarget == other._bIsRenderTarget && _bIsDepthStencil == other._bIsDepthStencil && _bIsShaderResource == other._bIsShaderResource && _bIsUnorderedAccess == other._bIsUnorderedAccess && _bIsTransient == other._bIsTransient && _bIsMemoryless == other._bIsMemoryless && _dimension == other._dimension && _sampleCount == other._sampleCount && _placement._heap == other._placement._heap && _placement._offsetBytes == other._placement._offsetBytes;
    }

    RHITextureUploadDesc::RHITextureUploadDesc() noexcept
        : _pData{ nullptr }
        , _sizeBytes{ 0 }
        , _mipLevels{ 0 }
        , _arraySlice{ 0 }
    {
    }

    RHIRenderPassInfo::RHIRenderPassInfo() noexcept
        : _pSwapChain{ nullptr }
        , _arrColorTarget{}
        , _depthTarget{ 0 }
        , _arrClearColor{}
        , _colorTargetCount{ 0 }
        , _width{ 0 }
        , _height{ 0 }
        , _clearDepth{ 1.0f }
        , _arrLoadOp{}
        , _depthLoadOp{ RHIRenderPassLoadOp::Clear }
        , _arrColorTargetSlice{}
        , _depthTargetSlice{ 0 }
        , _arrColorTargetMip{}
        , _depthTargetMip{ 0 }
        , _clearStencil{ 0 }
        , _bBindColor{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _arrStoreOp{}
        , _depthStoreOp{ RHIRenderPassStoreOp::Store }
    {
        for ( uint32 attachmentIndex = 0; attachmentIndex < kMaxColorAttachments; ++attachmentIndex )
        {
            _arrClearColor[attachmentIndex] = kDefaultClearColor;
            _arrLoadOp[attachmentIndex]     = RHIRenderPassLoadOp::Clear;
            _arrStoreOp[attachmentIndex]    = RHIRenderPassStoreOp::Store;
        }
    }

    RHIRenderPassBeginInfo RHIRenderPassBeginInfo::color( RHITextureHandle target, RHIRenderPassLoadOp loadOp, const float4& clearColor )
    {
        RHIRenderPassColorTarget colorTarget{};
        colorTarget._texture    = target;
        colorTarget._loadOp     = loadOp;
        colorTarget._clearColor = clearColor;
        return colors( &colorTarget, 1 );
    }

    RHIRenderPassBeginInfo RHIRenderPassBeginInfo::colors( const RHIRenderPassColorTarget* pTargets, uint32 count )
    {
        RHIRenderPassBeginInfo beginInfo{};
        RHIRenderPassInfo&     info = beginInfo._info;
        if ( count > kMaxColorAttachments )
        {
            // 앞 칸만 걸고 열면 셰이더가 쓰는 뒤 타깃이 빠진 채 그린다. 컬러 0 번 핸들 하나로 두어 `beginRenderPass` 가 열지 않고 알리게 한다.
            SW_LOG_ERROR_ID( "RHI.RenderPassColorOverflow", "render pass has %# color targets, at most %# - the pass is not opened", count, kMaxColorAttachments );
            info._colorTargetCount = 1;
            info._bBindColor       = SW_TRUE;
            return beginInfo;
        }
        for ( uint32 colorIndex = 0; colorIndex < count; ++colorIndex )
        {
            info._arrColorTarget[colorIndex] = pTargets[colorIndex]._texture;
            info._arrLoadOp[colorIndex]      = pTargets[colorIndex]._loadOp;
            info._arrStoreOp[colorIndex]     = pTargets[colorIndex]._storeOp;
            info._arrClearColor[colorIndex]  = pTargets[colorIndex]._clearColor;
        }
        info._colorTargetCount = count;
        info._bBindColor       = count > 0 ? SW_TRUE : SW_FALSE;
        return beginInfo;
    }

    RHIRenderPassBeginInfo RHIRenderPassBeginInfo::backBuffer( IRHISwapChain* pSwapChain, RHIRenderPassLoadOp loadOp, const float4& clearColor )
    {
        RHIRenderPassBeginInfo beginInfo = color( kRHIBackBufferTexture, loadOp, clearColor );
        beginInfo._info._pSwapChain      = pSwapChain;
        return beginInfo;
    }

    RHIRenderPassBeginInfo RHIRenderPassBeginInfo::depthOnly( RHITextureHandle depth, RHIRenderPassLoadOp loadOp, RHIRenderPassStoreOp storeOp, float32 clearDepth, uint8 clearStencil )
    {
        RHIRenderPassBeginInfo beginInfo{};
        beginInfo.setDepth( depth, loadOp, storeOp, clearDepth, clearStencil );
        return beginInfo;
    }

    RHIRenderPassBeginInfo& RHIRenderPassBeginInfo::setDepth( RHITextureHandle depth, RHIRenderPassLoadOp loadOp, RHIRenderPassStoreOp storeOp, float32 clearDepth, uint8 clearStencil )
    {
        _info._depthTarget  = depth;
        _info._depthLoadOp  = loadOp;
        _info._depthStoreOp = storeOp;
        _info._clearDepth   = clearDepth;
        _info._clearStencil = clearStencil;
        return *this;
    }

    RHIRenderPassBeginInfo& RHIRenderPassBeginInfo::setExtent( const RHIPhysicalExtent& extent )
    {
        _info._width  = extent._width;
        _info._height = extent._height;
        return *this;
    }

    bool RHI::findCommandLineBackend( const CommandLine& commandLine, RHIBackend& outBackend )
    {
        // 백엔드 플래그(`ArgumentList.xxx` 의 `SW_REGISTER_RHI_BACKEND_ARGUMENT`)는 명령줄 이름 철자로 등록된다.
        for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
        {
            if ( commandLine.isFlagGiven( info._pCommandLineName ) )
            {
                outBackend = info._backend;
                return true;
            }
        }

        // `-gv_rhiBackend=<이름>` 도 명시적 지정이다. 짧은 플래그만 보면 전역 변수로 고른 백엔드를
        // EngineConfig 기본값이 로그 없이 덮어쓴다. 값 자체는 updateFromCommandLine 이 이미 전역
        // 변수에 넣어 두었으므로 여기서는 그것을 읽는다.
        if ( commandLine.isArgumentProvided( SW_GLOBAL_VARIABLE_NAME( gv_rhiBackend ) ) )
        {
            outBackend = gv_rhiBackend;
            return true;
        }

        return false;
    }

    RHI::RHI()
        : _bindlessIndexValidatorBase{}
        , _bindlessIndexValidator{ _bindlessIndexValidatorBase }
        , _device{ nullptr }
        , _pSurface{ nullptr }
        , _pendingRHIBackend{ RHIBackend::SW_RHI_BACKEND_DEFAULT }
        , _committedRHIBackend{ RHIBackend::SW_RHI_BACKEND_DEFAULT }
        , _initResult{ RHIInitResult::NotStarted }
        , _bVSync{ SW_FALSE }
        , _bPendingBackendChange{ SW_FALSE }
        , _bPendingDeviceRecreate{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RHI::~RHI() = default;

    void RHI::setVSync( bool bVSync )
    {
        _bVSync = bVSync ? SW_TRUE : SW_FALSE;
        if ( _device != nullptr )
            _device->setVSync( bVSync );
    }

    bool RHI::initialize( IRenderSurface* pSurface )
    {
        _pSurface   = pSurface;
        _initResult = RHIInitResult::Failed;
        // 우선순위: 명시한 CLI > 지금 전역 변수 값 > OS 기본값 > 처음으로 쓸 수 있는 것
        RHIBackend currentBackend = gv_rhiBackend;

        // 커맨드라인이 고른 것은 폴백하지 않는다. 쓸 수 없으면 아래에서 에러로 선다.
        // 조용히 다른 백엔드로 뜨면 "네 백엔드를 확인했다" 가 거짓이 된다.
        RHIBackend commandLineBackend{};
        const bool bCommandLineOverride = RHI::findCommandLineBackend( engine::getSubsystem<CommandLine>(), commandLineBackend );
        if ( bCommandLineOverride )
        {
            currentBackend = commandLineBackend;
        }
        else if ( RHIAvailability::isAvailable( currentBackend ) == false )
        {
            // 설정 · 사용자 설정이 고른 백엔드(지난 실행의 선택일 수 있다)가 이 빌드에 없다 - 기동은 하되 말없이 바꾸지 않는다(언리얼도 지원하는 RHI 로 내려가며 로그를 남긴다).
            const RHIBackend platformBackend = RHIAvailability::getPlatformDefaultBackend();
            // 설정 파일은 플랫폼 공용이고 기본값이 Direct3D 다(쿠킹 표 `default_rhi_backend`). Direct3D 가 플랫폼 표에 없는 곳(Linux · Android · 웹)에서 그것을 못 쓰는 것은 고칠 일이 아니라 알림이다.
            if ( currentBackend == RHIBackend::DirectX11 || currentBackend == RHIBackend::DirectX12 )
            {
                SW_LOG_INFO_ID( "RHI.ConfiguredDirect3DOffWindows", "설정한 RHI 백엔드 '%#' 는 %# 에 없다 - '%#' 로 띄운다", getBackendTypeName( currentBackend ), build::kPlatformName,
                                getBackendTypeName( platformBackend ) );
            }
            else
            {
                SW_LOG_WARNING_ID( "RHI.ConfiguredBackendUnavailable", "The configured RHI backend '%#' is not available in this build - starting with '%#' (pass -<backend> to require one)",
                                   getBackendTypeName( currentBackend ), getBackendTypeName( platformBackend ) );
            }
            currentBackend = platformBackend;
        }

        if ( RHIAvailability::isAvailable( currentBackend ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.RequestedRHIBackendUnavailable", "Requested RHI backend is unavailable on this platform." );
            _initResult = RHIInitResult::BackendNotBuilt;
            return false;
        }

        gv_rhiBackend = currentBackend;
        SW_LOG_INFO_ID( "RHI.InitializingRHIBackend", "Initializing RHI with backend: %#", getBackendTypeName( currentBackend ) );

        _initResult = initializeDevice( currentBackend );
        if ( _initResult != RHIInitResult::Succeeded )
            return false;

        SW_LOG_INFO_ID( "RHI.RHIInitializedSuccessfully", "RHI initialized successfully." );
        _committedRHIBackend = currentBackend;
        _pendingRHIBackend   = currentBackend;
        return true;
    }

    void RHI::shutdown()
    {
        if ( _device != nullptr )
        {
            _device->shutdown();
            _device.reset();
        }
        // 디바이스가 모두 사라진 뒤에 MODULE DLL 을 내린다. 그래야 FreeLibrary 가 안전하다.
        engine::getSubsystem<RHIBackendRegistrySubsystem>().unloadModules();
    }

    bool RHI::recreateSurfaceForSwap( IRenderSurface* pSurface, const RHIBackend previousBackend, const RHIBackend nextBackend )
    {
        const bool bRequiresRecreate = RHIAvailability::getStaticCapabilities( previousBackend )._bRequiresWindowRecreate != SW_FALSE || RHIAvailability::getStaticCapabilities( nextBackend )._bRequiresWindowRecreate != SW_FALSE;
        if ( bRequiresRecreate == false || pSurface == nullptr )
            return true;
        return pSurface->recreateSurface();
    }

    RHIInitResult RHI::initializeDevice( RHIBackend backend )
    {
        _device = engine::getSubsystem<RHIBackendRegistrySubsystem>().createDevice( backend );
        if ( _device == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.FailedCreateRHIDevice", "Failed to create RHI Device!" );
            return RHIInitResult::Failed;
        }

        _device->setRenderSurface( _pSurface );
        _device->setVSync( _bVSync == SW_TRUE );
        _device->setBindlessIndexValidatorSlot( &_bindlessIndexValidator ); // 렌더 스레드가 서기 전 — 붙은 검사는 백엔드를 바꿔도 그대로다

        if ( _device->initialize() == false )
        {
            SW_LOG_ERROR_ID( "RHI.FailedInitializeRHIDevice", "Failed to initialize RHI Device!" );
            const RHIInitResult result = _device->getInitResult();
            _device.reset();
            return result;
        }
        return RHIInitResult::Succeeded;
    }

    bool RHI::recreateDevice( RHIBackend backend )
    {
        if ( RHIAvailability::isAvailable( backend ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.RecreateDeviceBackendUnavailable", "recreateDevice: backend unavailable" );
            return false;
        }

        const RHIBackend previousBackend = _committedRHIBackend;

        if ( _device )
        {
            // 죽기 직전의 통보(RHIRenderResource::releaseAllForDevice)는 shutdown 이 스스로 낸다. 여기서 손으로 훑지 않는다.
            _device->waitIdle( RHIWaitIdleReason::Shutdown );
            _device->shutdown();
            _device.reset();
        }

        if ( recreateSurfaceForSwap( _pSurface, previousBackend, backend ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.RecreateDeviceRenderSurfaceCould", "recreateDevice: render surface could not be recreated for %# -> %#", getBackendTypeName( previousBackend ),
                             getBackendTypeName( backend ) );
            return false;
        }

        gv_rhiBackend = backend;
        if ( initializeDevice( backend ) != RHIInitResult::Succeeded )
            return false;

        SW_LOG_INFO_ID( "RHI.SoftRecreatedDevice", "Soft-recreated device: %#", getBackendTypeName( backend ) );
        _committedRHIBackend = backend;
        _pendingRHIBackend   = backend;
        return true;
    }

    void RHI::applyBindlessIndexValidatorChanges()
    {
        if ( _bindlessIndexValidator.isDirty() == false )
            return;
        if ( _device != nullptr )
            _device->flushRenderThread(); // 병렬 기록이 지금 사슬을 읽는다 — 비운 뒤에 바꾼다
        (void)_bindlessIndexValidator.applyAtFrameBoundary();
    }

    void RHI::schedulePendingBackendChange( RHIBackend requested )
    {
        if ( RHIAvailability::isAvailable( requested ) == false )
        {
            SW_LOG_WARNING_ID( "RHI.BackendUnavailableReverting", "Backend %# unavailable — reverting.", static_cast<int32>( requested ) );
            gv_rhiBackend = _committedRHIBackend;
            return;
        }

        if ( requested == _committedRHIBackend )
        {
            // 적용 전에 원래 백엔드로 되돌린 요청(Reset All 을 되돌리기)은 앞의 예약을 거둔다. 잃은 장치의 다시 만들기는 남긴다.
            _pendingRHIBackend     = _committedRHIBackend;
            _bPendingBackendChange = _bPendingDeviceRecreate;
            return;
        }

        SW_LOG_INFO_ID( "RHI.RHIBackendChangeQueued", "RHI Backend change queued: %# → %#", getBackendTypeName( _committedRHIBackend ), getBackendTypeName( requested ) );
        _pendingRHIBackend     = requested;
        _bPendingBackendChange = SW_TRUE;
    }

    RHIBackend RHI::consumePendingBackendChange()
    {
        _bPendingBackendChange  = SW_FALSE;
        _bPendingDeviceRecreate = SW_FALSE;
        return _pendingRHIBackend;
    }

    void RHI::scheduleDeviceRecreate()
    {
        SW_LOG_INFO_ID( "RHI.DeviceRecreateQueued", "Device recreate queued after device loss: %#", getBackendTypeName( _committedRHIBackend ) );
        _pendingRHIBackend      = _committedRHIBackend;
        _bPendingBackendChange  = SW_TRUE;
        _bPendingDeviceRecreate = SW_TRUE;
    }

    bool RHI::canRecreateAfterDeviceLost( RHIBackend backend )
    {
        switch ( backend )
        {
            case RHIBackend::DirectX11:
            case RHIBackend::DirectX12:
            case RHIBackend::Vulkan:
                return true;
            case RHIBackend::OpenGL:
            case RHIBackend::WebGPU:
            case RHIBackend::Count:
                return false;
        }
        return false; // 열거 범위 밖 값 — 다시 만들 백엔드가 아니다
    }

    const utf8* RHI::getBackendTypeName( RHIBackend backend )
    {
        const RHIBackendInfo* pInfo = RHIBackendInfoTable::find( backend );
        return pInfo != nullptr ? pInfo->_pName : "Unknown";
    }
} // namespace sw
