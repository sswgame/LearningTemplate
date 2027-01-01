#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/GL/OpenGLRHIDevice.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/GL/IOpenGLPlatformContext.h"
#include "Engine/Rendering/Graphics/RHI/GL/OpenGLRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIStaticSamplerDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include <glad/gl.h>

namespace sw
{
    namespace
    {
        /** @brief GPU 메모리 질의의 확장 상수와 확장 확인입니다. */
        struct OpenGLRHIUtil
        {
            // GPU 메모리 질의 토큰. glad 는 이 벤더 확장을 싣지 않아 값을 직접 둔다(GL 레지스트리의 값).
            static constexpr GLenum kGPUMemoryInfoTotalAvailableNvx   = 0x9048; ///< GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX (KB)
            static constexpr GLenum kGPUMemoryInfoCurrentAvailableNvx = 0x9049; ///< GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX (KB)
            static constexpr GLenum kTextureFreeMemoryAti             = 0x87FC; ///< TEXTURE_FREE_MEMORY_ATI (KB × 4)

            /** @brief 컨텍스트가 이 확장을 제공하는지 확인합니다(`glGetStringi( GL_EXTENSIONS, … )`). 컨텍스트가 붙은 스레드에서 부릅니다. */
            static bool hasGlExtension( const utf8* pName )
            {
                GLint extensionCount{ 0 };
                glGetIntegerv( GL_NUM_EXTENSIONS, &extensionCount );
                for ( GLint extensionIndex = 0; extensionIndex < extensionCount; ++extensionIndex )
                {
                    const GLubyte* pExtension = glGetStringi( GL_EXTENSIONS, static_cast<GLuint>( extensionIndex ) );
                    if ( pExtension != nullptr && StringUtil::equals( reinterpret_cast<const utf8*>( pExtension ), pName ) )
                        return true;
                }
                return false;
            }
        };

        /**
         * @brief KHR_debug 메시지를 엔진 로그로 보냅니다. DX11/DX12 디버그 레이어(flushDebugMessages) · Vulkan 검증 레이어와 같은 자리입니다.
         * @details GL 오류가 로그에 나오는 경로는 이것뿐입니다(엔진은 glGetError 를 부르지 않습니다). 이 콜백이 있어야 드로우가 정상으로
         *          나가고 화면만 비는 결함이 스모크의 `[Error]` 수로 드러납니다.
         *          알림(NOTIFICATION)은 드라이버 잡담("Buffer detailed info")이라 glDebugMessageControl 로 아예 끕니다.
         */
        void GLAPIENTRY onOpenGLDebugMessage( GLenum /*source*/, GLenum type, GLuint id, GLenum severity, GLsizei /*length*/, const GLchar* pMessage,
                                              const void* /*pUserParam*/ )
        {
            if ( pMessage == nullptr || severity == GL_DEBUG_SEVERITY_NOTIFICATION )
                return;
            // 성능 안내(상태에 따른 셰이더 재컴파일 · 픽셀 전송 동기화, NVIDIA 가 낸다)는 되읽기마다 나온다. 언리얼처럼 상세 로그로 둔다 — Info 로 두면 타깃을 되읽는 패널을 연 동안 출력 로그가 프레임마다 는다.
            if ( type == GL_DEBUG_TYPE_PERFORMANCE && severity != GL_DEBUG_SEVERITY_HIGH )
            {
                SW_LOG_TRACE_ID( "OpenGL.GLDebugPerformance", "GL performance note %#: %#", static_cast<uint32>( id ), pMessage );
                return;
            }
            if ( type == GL_DEBUG_TYPE_ERROR || severity == GL_DEBUG_SEVERITY_HIGH )
                SW_LOG_ERROR_ID( "OpenGL.GLDebug", "GL debug %#: %#", static_cast<uint32>( id ), pMessage );
            else if ( severity == GL_DEBUG_SEVERITY_MEDIUM )
                SW_LOG_WARNING_ID( "OpenGL.GLDebug", "GL debug %#: %#", static_cast<uint32>( id ), pMessage );
            else
                SW_LOG_TRACE_ID( "OpenGL.GLDebug", "GL debug %#: %#", static_cast<uint32>( id ), pMessage );
        }
    } // namespace

    OpenGLProgramCache::OpenGLProgramCache()
        : _binaries{}
        , _file{}
        , _listBinaryFormat{}
        , _driverHash{ 0 }
        , _buildTime{}
        , _cachedTime{}
        , _cachedCount{ 0 }
        , _builtCount{ 0 }
    {
    }

    void OpenGLProgramCache::initialize( Duration saveInterval )
    {
        // 지원 형식이 0 개인 드라이버에서는 바이너리를 뜨지도 올리지도 못한다. 모르는 형식을 올리면 GL_INVALID_ENUM 이 난다.
        // https://registry.khronos.org/OpenGL/extensions/ARB/ARB_get_program_binary.txt
        GLint formatCount{ 0 };
        glGetIntegerv( GL_NUM_PROGRAM_BINARY_FORMATS, &formatCount );
        if ( formatCount <= 0 )
        {
            SW_LOG_INFO_ID( "OpenGL.ProgramCacheUnsupported", "드라이버가 프로그램 바이너리 형식을 하나도 내지 않습니다 - 프로그램은 모두 SPIR-V 로 짓습니다." );
            return;
        }
        vector<GLint> listFormat( static_cast<size_t>( formatCount ), 0 );
        glGetIntegerv( GL_PROGRAM_BINARY_FORMATS, listFormat.data() );
        _listBinaryFormat.assign( listFormat.begin(), listFormat.end() );

        const auto readString = []( GLenum name )
        {
            const GLubyte* pText = glGetString( name );
            return pText != nullptr ? string_view{ reinterpret_cast<const utf8*>( pText ) } : string_view{};
        };
        _driverHash = RHIProgramBinaryTable::computeDriverHash( readString( GL_VENDOR ), readString( GL_RENDERER ), readString( GL_VERSION ) );

        // GL 은 장치 ID 가 없어 드라이버 키 하나가 파일을 가른다(`RHIPipelineCacheFile::makeRelativePath` 의 드라이버 판 칸).
        const AbsolutePath path = ProcessRoots::get()._cache.join( RHIPipelineCacheFile::makeRelativePath( "gl_program_cache", 0u, 0u, _driverHash ) );
        vector<uint8>      listCacheData;
        _file.open( path, saveInterval, SW_DELEGATE_METHOD( RHIPipelineCacheSerializeDelegate, &OpenGLProgramCache::serialize, this ), listCacheData );
        const expected<void> loaded = _binaries.load( listCacheData, _driverHash );
        if ( loaded.has_value() == false )
            SW_LOG_WARNING_ID( "OpenGL.ProgramCacheRejected", "프로그램 바이너리 캐시를 쓸 수 없습니다(%#) - 프로그램을 SPIR-V 로 짓고 파일을 다시 씁니다.", loaded.error().message() );
        else
            SW_LOG_INFO_ID( "OpenGL.ProgramCacheLoaded", "프로그램 바이너리 캐시를 읽었습니다(바이너리 %# 바이트).", _binaries.getByteCount() );
    }

    bool OpenGLProgramCache::serialize( vector<uint8>& outBytes )
    {
        return _binaries.serialize( _driverHash, outBytes );
    }

    void OpenGLProgramCache::shutdown()
    {
        _file.saveAndClose();
        if ( _cachedCount + _builtCount > 0 )
        {
            SW_LOG_INFO_ID( "OpenGL.ProgramCacheStats", "프로그램: 캐시 바이너리 %# 개(%# ms), SPIR-V 빌드 %# 개(%# ms).", _cachedCount, _cachedTime.toMilliseconds(),
                            _builtCount, _buildTime.toMilliseconds() );
        }
        _listBinaryFormat.clear();
        _cachedCount = 0;
        _builtCount  = 0;
        _buildTime   = Duration{};
        _cachedTime  = Duration{};
    }

    void OpenGLProgramCache::store( uint64 key, uint32 program, MonotonicNanoseconds buildStart )
    {
        storeBinary( key, program );
        ++_builtCount;
        _buildTime += MonotonicClock::now() - buildStart;
    }

    uint32 OpenGLProgramCache::createProgram( uint64 key )
    {
        uint32        binaryFormat{ 0 };
        vector<uint8> binary;
        if ( _listBinaryFormat.empty() || _binaries.tryGet( key, binaryFormat, binary ) == false )
            return 0;
        // 모르는 형식을 올리면 GL_INVALID_ENUM(디버그 출력 오류)이라 먼저 거른다. 아는 형식인데 드라이버가 거절하면 오류 없이 LINK_STATUS 만 false 다.
        // https://registry.khronos.org/OpenGL/extensions/ARB/ARB_get_program_binary.txt
        const MonotonicNanoseconds loadStart = MonotonicClock::now();
        GLuint                     program{ 0 };
        GLint                      isLinked{ GL_FALSE };
        if ( VectorUtil::contains( _listBinaryFormat, binaryFormat ) )
        {
            program = glCreateProgram();
            glProgramParameteri( program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE );
            glProgramBinary( program, static_cast<GLenum>( binaryFormat ), binary.data(), static_cast<GLsizei>( binary.size() ) );
            glGetProgramiv( program, GL_LINK_STATUS, &isLinked );
        }
        if ( isLinked == GL_TRUE )
        {
            ++_cachedCount;
            _cachedTime += MonotonicClock::now() - loadStart;
            return program;
        }
        if ( program != 0 )
            glDeleteProgram( program );
        _binaries.remove( key );
        SW_LOG_INFO_ID( "OpenGL.ProgramBinaryRejected", "드라이버가 캐시한 프로그램 바이너리를 거절했습니다(형식 %#) - SPIR-V 로 짓습니다.", binaryFormat );
        return 0;
    }

    void OpenGLProgramCache::storeBinary( uint64 key, uint32 program )
    {
        if ( _listBinaryFormat.empty() )
            return;
        GLint length{ 0 };
        glGetProgramiv( program, GL_PROGRAM_BINARY_LENGTH, &length );
        if ( length <= 0 )
            return;
        vector<uint8> binary( static_cast<size_t>( length ), uint8{ 0 } );
        GLsizei       written{ 0 };
        GLenum        binaryFormat{ 0 };
        glGetProgramBinary( program, length, &written, &binaryFormat, binary.data() );
        if ( written <= 0 )
            return;
        binary.resize( static_cast<size_t>( written ) );
        _binaries.store( key, static_cast<uint32>( binaryFormat ), std::move( binary ) );
    }

    OpenGLRHIDevice::OpenGLRHIDevice( uint32 deviceGeneration )
        : IRHIDevice{ deviceGeneration }
        , _pHDC{ nullptr }
        , _pHRC{ nullptr }
        , _vao{ 0 }
        , _meshVao{ 0 }
        , _defaultSampler{ 0 }
        , _materialSampler{ 0 }
        , _engineSampler{ 0 }
        , _contextOwnerThread{}
        , _contextOwnedStartNanos{ 0 }
        , _contextReleased{}
        , _gpuBuffers{ _frameFenceRing }
        , _pendingBufferMutex{}
        , _listPendingBufferCreate{}
        , _defaultTexture{ 0 }
        , _pendingBufferCount{ 0 }
        , _bindless{}
        , _gpuTextures{ _frameFenceRing }
        , _mapCompositeFbo{}
        , _arrTimestampQuery{}
        , _pipelineStates{ _frameFenceRing }
        , _arrFrameDoneSync{}
        , _transferQueue{ _transferSerials }
        , _readbackTable{}
        , _stagingRing{}
        , _readbackRing{}
        , _frameStreamContext{ nullptr }
        , _programCache{}
        , _arrRootConstantUbo{}
        , _lastVsync{ kVsyncNotApplied }
        , _bTimestampReady{ SW_FALSE }
        , _bInitialized{ SW_FALSE }
        , _bNvxMemoryInfo{ SW_FALSE }
        , _bAtiMemoryInfo{ SW_FALSE }
        , _bTextureASTC{ SW_FALSE }
        , _bTextureETC2{ SW_FALSE }
        , _bWaveOperations{ SW_FALSE }
        , _bVertexPipelineShaderWrites{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    OpenGLRHIDevice::~OpenGLRHIDevice()
    {
        shutdown();
    }

    IRHICommandContext* OpenGLRHIDevice::getFrameStreamContext()
    {
        return _frameStreamContext.get();
    }

    bool OpenGLRHIDevice::queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget )
    {
        const bool bNoMemoryInfo = _bNvxMemoryInfo == SW_FALSE && _bAtiMemoryInfo == SW_FALSE;
        if ( _bInitialized == SW_FALSE || bNoMemoryInfo )
            return false;

        // 확장 값은 KB 단위이고, 다른 프로세스가 쓰는 양까지 포함한 디바이스 전체 값이다. 그래서 추적기를 빼 "엔진 밖"을 내지 않는다(Scope Device).
        const ScopedContext contextScope( this );
        if ( contextScope.isHeld() == false )
            return false;
        if ( _bNvxMemoryInfo == SW_TRUE )
        {
            GLint totalKb{ 0 };
            GLint currentKb{ 0 };
            glGetIntegerv( OpenGLRHIUtil::kGPUMemoryInfoTotalAvailableNvx, &totalKb );
            glGetIntegerv( OpenGLRHIUtil::kGPUMemoryInfoCurrentAvailableNvx, &currentKb );
            if ( totalKb <= 0 )
                return false;
            // 사용량은 총량에서 남은 양을 뺀 값이라 makeKnown 의 "예산 - 사용량" 이 드라이버가 답한 남은 양과 같다(총량을 넘는 남은 양은 총량으로 자른다).
            const uint64 totalBytes   = static_cast<uint64>( totalKb ) * constant::memory::kBytesPerKilobyte;
            const uint64 currentBytes = currentKb > 0 ? MathUtil::min( static_cast<uint64>( currentKb ) * constant::memory::kBytesPerKilobyte, totalBytes ) : 0;
            const uint64 usedBytes    = totalBytes - currentBytes;
            outBudget                 = RHIMemoryBudget::makeKnown( RHIMemoryScope::Device, usedBytes, usedBytes, totalBytes );
            return true;
        }

        // ATI 는 풀별 [남은 양, 가장 큰 덩어리, 보조 남은 양, 보조 가장 큰 덩어리] 를 준다. 총량은 알려 주지 않는다.
        GLint arrTextureFreeKb[4]{};
        glGetIntegerv( OpenGLRHIUtil::kTextureFreeMemoryAti, arrTextureFreeKb );
        if ( arrTextureFreeKb[0] <= 0 )
            return false;
        outBudget._scope           = RHIMemoryScope::Device;
        outBudget._availableBytes  = static_cast<uint64>( arrTextureFreeKb[0] ) * constant::memory::kBytesPerKilobyte;
        outBudget._bAvailableKnown = SW_TRUE;
        return true;
    }

    RHIBufferHandle OpenGLRHIDevice::createGlBuffer( const OpenGLBufferCreateDesc& desc )
    {
        if ( _bInitialized == SW_FALSE || desc._sizeBytes == 0 )
            return nullptr;
        if ( isGraphicsContextCurrent() )
            return storeGlBuffer( createGlBufferName( desc._sizeBytes, desc._usage, desc._pData, desc._dataBytes ), desc._sizeBytes );

        // 컨텍스트를 기다리지 않는다. 기다리면 렌더 스레드가 프레임 동안 쥔 컨텍스트를 두고 워커가 겨룬다(`OpenGL.GLContextNotAcquired`).
        OpenGLPendingBufferCreate pending{};
        pending._buffer    = _gpuBuffers.insert( OpenGLBufferRecord{ 0, desc._sizeBytes } );
        pending._sizeBytes = desc._sizeBytes;
        pending._usage     = desc._usage;
        if ( desc._pData != nullptr && desc._dataBytes > 0 )
        {
            const uint8* pBytes = static_cast<const uint8*>( desc._pData );
            pending._listInitialByte.insert( pending._listInitialByte.end(), pBytes, pBytes + desc._dataBytes );
        }
        const RHIBufferHandle buffer = pending._buffer;
        scoped_lock<mutex>    lock{ _pendingBufferMutex };
        _listPendingBufferCreate.push_back( std::move( pending ) );
        _pendingBufferCount.store( static_cast<uint32>( _listPendingBufferCreate.size() ), std::memory_order_release );
        return buffer;
    }

    uint32 OpenGLRHIDevice::createGlBufferName( uint32 sizeBytes, uint32 usage, const void* pData, uint32 dataBytes )
    {
        // 대상은 늘 GL_COPY_WRITE_BUFFER 다. GL_ELEMENT_ARRAY_BUFFER 는 걸린 VAO 의 상태라, 렌더 스레드가 드로우를 준비하다 이름을 풀며 만들면 그 VAO 의 인덱스 버퍼가 바뀐다.
        // 버퍼 객체는 만든 뒤 어느 대상에나 건다(https://registry.khronos.org/OpenGL-Refpages/gl4/html/glBindBuffer.xhtml).
        GLuint name{ 0 };
        glGenBuffers( 1, &name );
        if ( name == 0 )
            return 0;
        // 할당은 @p sizeBytes, 채우기는 @p dataBytes 다. 둘이 다르면(정렬로 늘린 할당) glBufferData 에 원본을 넘기지 않는다. 넘기면 GL 이 원본 끝 뒤를 읽는다.
        const bool bFullData = pData != nullptr && dataBytes == sizeBytes;
        glBindBuffer( GL_COPY_WRITE_BUFFER, name );
        glBufferData( GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>( sizeBytes ), bFullData ? pData : nullptr, static_cast<GLenum>( usage ) );
        const bool bHasData = pData != nullptr && dataBytes > 0;
        if ( bHasData && bFullData == false )
            glBufferSubData( GL_COPY_WRITE_BUFFER, 0, static_cast<GLsizeiptr>( dataBytes ), pData );
        glBindBuffer( GL_COPY_WRITE_BUFFER, 0 );
        return name;
    }

    void OpenGLRHIDevice::createPendingBuffers()
    {
        vector<OpenGLPendingBufferCreate> listPending;
        {
            scoped_lock<mutex> lock{ _pendingBufferMutex };
            listPending.swap( _listPendingBufferCreate );
            _pendingBufferCount.store( 0, std::memory_order_relaxed );
        }
        for ( const OpenGLPendingBufferCreate& pending : listPending )
        {
            OpenGLBufferRecord* pRecord = _gpuBuffers.find( pending._buffer );
            if ( pRecord == nullptr )
                continue; // 만들기 전에 놓았다. 지울 GL 이름이 없다
            const void* pData = pending._listInitialByte.empty() ? nullptr : pending._listInitialByte.data();
            pRecord->_glName  = createGlBufferName( pending._sizeBytes, pending._usage, pData, static_cast<uint32>( pending._listInitialByte.size() ) );
            if ( pRecord->_glName == 0 )
            {
                SW_LOG_ERROR_ID( "OpenGL.DeferredBufferCreateFailed", "glGenBuffers returned no name for deferred buffer %# (%# bytes); draws that use it are dropped", pending._buffer.getPacked(),
                                 pending._sizeBytes );
            }
        }
    }

    bool OpenGLRHIDevice::ensureRootConstantUbo( RHIBindPoint point )
    {
        uint32& outUbo = _arrRootConstantUbo[static_cast<uint32>( point )];
        if ( outUbo != 0 )
            return true;
        if ( _bInitialized == SW_FALSE )
            return false;

        constexpr GLsizeiptr kBlockBytes = static_cast<GLsizeiptr>( shaderslot::kRootConstantDwords * sizeof( uint32 ) );
        GLuint               ubo{ 0 };
        glCreateBuffers( 1, &ubo ); // 초기화가 GL 4.5 함수를 확인했다
        glNamedBufferStorage( ubo, kBlockBytes, nullptr, GL_DYNAMIC_STORAGE_BIT );
        outUbo = ubo;
        return outUbo != 0;
    }

    void OpenGLRHIDevice::attachTextureToFramebuffer( uint32 attachment, const OpenGLTextureRecord& record, uint32 slice, uint32 mip )
    {
        // 레벨이 곧 밉이다 — 다운샘플 체인이 밉 하나에 그린다.
        if ( record._target == GL_TEXTURE_2D || record._target == GL_TEXTURE_2D_MULTISAMPLE )
            glFramebufferTexture2D( GL_FRAMEBUFFER, attachment, record._target, record._texture, static_cast<GLint>( mip ) );
        else
            glFramebufferTextureLayer( GL_FRAMEBUFFER, attachment, record._texture, static_cast<GLint>( mip ), static_cast<GLint>( slice ) ); // 큐브는 층 = 면
    }

    uint32 OpenGLRHIDevice::ensureCompositeFboMrt( const RHITextureHandle* pColor, const uint16* pColorSlice, const uint8* pColorMip, uint32 colorCount, RHITextureHandle depth,
                                                   uint32 depthSlice, uint32 depthMip )
    {
        CompositeFboKey key{};
        key._colorCount = MathUtil::min( colorCount, kMaxColorAttachments );
        for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
        {
            key._arrColor[colorIndex]      = pColor[colorIndex];
            key._arrColorSlice[colorIndex] = pColorSlice != nullptr ? pColorSlice[colorIndex] : uint16{ 0 };
            key._arrColorMip[colorIndex]   = pColorMip != nullptr ? pColorMip[colorIndex] : uint8{ 0 };
        }
        key._depth      = depth;
        key._depthSlice = static_cast<uint16>( depthSlice );
        key._depthMip   = static_cast<uint8>( depthMip );

        auto existing = _mapCompositeFbo.find( key );
        if ( existing != _mapCompositeFbo.end() )
            return existing->second;

        const OpenGLTextureRecord* arrColorRecord[kMaxColorAttachments]{};
        uint16                     arrColorSlice[kMaxColorAttachments]{};
        uint8                      arrColorMip[kMaxColorAttachments]{};
        uint32                     attachedColors{ 0 };
        for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
        {
            if ( key._arrColor[colorIndex] == nullptr )
                continue;
            const OpenGLTextureRecord* pRecord                 = resolveTexture( key._arrColor[colorIndex] );
            const bool                 bInvalidColorAttachment = pRecord == nullptr || pRecord->_bDepthStencil != SW_FALSE || key._arrColorSlice[colorIndex] >= pRecord->_arraySize ||
                                                                 key._arrColorMip[colorIndex] >= pRecord->_mipLevels;
            if ( bInvalidColorAttachment )
                return 0;
            arrColorSlice[attachedColors]    = key._arrColorSlice[colorIndex];
            arrColorMip[attachedColors]      = key._arrColorMip[colorIndex];
            arrColorRecord[attachedColors++] = pRecord;
        }

        const OpenGLTextureRecord* pDepthRecord{ nullptr };
        if ( depth != nullptr )
        {
            pDepthRecord                       = resolveTexture( depth );
            const bool bInvalidDepthAttachment = pDepthRecord == nullptr || pDepthRecord->_bDepthStencil == SW_FALSE || depthSlice >= pDepthRecord->_arraySize || depthMip >= pDepthRecord->_mipLevels;
            if ( bInvalidDepthAttachment )
                return 0;
        }
        if ( attachedColors == 0 && pDepthRecord == nullptr )
            return 0;

        GLuint fbo{ 0 };
        glGenFramebuffers( 1, &fbo );
        glBindFramebuffer( GL_FRAMEBUFFER, fbo );
        GLenum arrDrawBuffer[kMaxColorAttachments]{};
        for ( uint32 colorIndex = 0; colorIndex < attachedColors; ++colorIndex )
        {
            attachTextureToFramebuffer( GL_COLOR_ATTACHMENT0 + colorIndex, *arrColorRecord[colorIndex], arrColorSlice[colorIndex], arrColorMip[colorIndex] );
            arrDrawBuffer[colorIndex] = GL_COLOR_ATTACHMENT0 + colorIndex;
        }
        if ( attachedColors == 0 )
        {
            glDrawBuffer( GL_NONE );
            glReadBuffer( GL_NONE );
        }
        else
        {
            glDrawBuffers( static_cast<GLsizei>( attachedColors ), arrDrawBuffer );
        }

        if ( pDepthRecord != nullptr )
        {
            const GLenum depthAttachment = ( pDepthRecord->_format == RHIFormat::D24_UNORM_S8_UINT ) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
            attachTextureToFramebuffer( depthAttachment, *pDepthRecord, depthSlice, depthMip );
        }

        const GLenum status = glCheckFramebufferStatus( GL_FRAMEBUFFER );
        glBindFramebuffer( GL_FRAMEBUFFER, 0 );
        if ( status != GL_FRAMEBUFFER_COMPLETE )
        {
            // status==0 은 "불완전" 이 아니라 glCheckFramebufferStatus 자체가 실패했다는 뜻이다.
            // 실질적으로 현재 GL 컨텍스트가 없다는 신호다(GL 컨텍스트는 스레드 전용이고, 백엔드
            // 핫스왑은 Windows 에서 창과 컨텍스트를 통째로 재생성한다). 둘을 같은 문구로 찍으면
            // 첨부 포맷 문제인 줄 알고 엉뚱한 데를 파게 된다.
            if ( status == 0 )
            {
                SW_LOG_WARNING_ID( "OpenGL.CompositeFBOCheckFailed", "Composite FBO check failed - there is no current GL context "
                                                                     "(check thread binding, or window/context recreation during a backend hot swap)." );
            }
            else
            {
                SW_LOG_WARNING_ID( "OpenGL.CompositeFBOIncompleteStatus", "Composite FBO incomplete (status=%#).", static_cast<uint32>( status ) );
            }
            glDeleteFramebuffers( 1, &fbo );
            return 0;
        }
        _mapCompositeFbo.emplace( key, fbo );
        return fbo;
    }

    uint32 OpenGLRHIDevice::resolveGlBuffer( RHIBufferHandle handle )
    {
        // 대기열이 비면 원자 읽기 하나로 끝난다. 컨텍스트가 없는 스레드는 만들 수 없어 이름 0 을 받는다(부르는 쪽 규칙 위반).
        if ( _pendingBufferCount.load( std::memory_order_acquire ) != 0 && isGraphicsContextCurrent() )
            createPendingBuffers();
        const OpenGLBufferRecord* pSlot = _gpuBuffers.find( handle );
        return pSlot != nullptr ? pSlot->_glName : 0;
    }

    uint32 OpenGLRHIDevice::resolveGlBufferSize( RHIBufferHandle handle ) const
    {
        const OpenGLBufferRecord* pSlot = _gpuBuffers.find( handle );
        return pSlot != nullptr ? pSlot->_sizeBytes : 0;
    }

    RHIBufferHandle OpenGLRHIDevice::storeGlBuffer( uint32 glName, uint32 sizeBytes )
    {
        if ( glName == 0 )
            return nullptr;
        return _gpuBuffers.insert( OpenGLBufferRecord{ glName, sizeBytes } );
    }

    OpenGLRHIDevice::OpenGLTextureRecord* OpenGLRHIDevice::resolveTexture( RHITextureHandle handle )
    {
        return _gpuTextures.find( handle );
    }

    const OpenGLRHIDevice::OpenGLTextureRecord* OpenGLRHIDevice::resolveTexture( RHITextureHandle handle ) const
    {
        return _gpuTextures.find( handle );
    }

    bool OpenGLRHIDevice::isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const
    {
        return _bindless.isLive( space, index );
    }

    // 길이 유지(긴 함수 정리 기준): 컨텍스트 · 확장 확인 · 기본 객체 생성의 순서가 곧 의미라 나누지 않는다(나누면 순서를 여러 곳에서 읽는다).
    bool OpenGLRHIDevice::initializeInternal( const RHIDeviceDesc& deviceDesc )
    {
        const RHISwapChainDesc& desc = deviceDesc._swapChain;
        if ( _bInitialized == SW_TRUE )
            return true;

        if ( deviceDesc._pipelineCacheSaveInterval <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "OpenGL.PipelineCacheSaveIntervalMissing", "EngineConfig _rhi._pipelineCacheSaveInterval 은 0 보다 커야 합니다 - OpenGL 백엔드를 켜지 않습니다" );
            return false;
        }
        _swapChain.setRotation( RHISurfaceRotation{ RHISurfaceTransform::Identity, desc._extent } );
        if ( deviceDesc._bSoftwareAdapter )
            SW_LOG_WARNING_ID( "OpenGL.SoftwareAdapterIgnored", "_rhi._bSoftwareAdapter is ignored on OpenGL (the driver decides)" );
        // GL 에는 자원의 할당 크기를 물을 API 가 없다. 추적기는 서술(버퍼 크기 · 텍스처 서술)로 계산한 논리 크기다.
        getMemoryTracker().setSizeBasis( RHIMemorySizeBasis::Logical );

        // 플랫폼 컨텍스트 생성(WGL · GLX · EGL)은 `IOpenGLPlatformContext` 구현(GL/Windows · GL/Linux)이 맡는다. 디바이스는 플랫폼 분기를 갖지 않는다.
        _platformContext = IOpenGLPlatformContext::create( desc._surfaceType );
        if ( _platformContext == nullptr )
            return false;

        OpenGLContextHandles contextHandles{};
        if ( _platformContext->initialize( desc, contextHandles ) == false )
        {
            _platformContext.reset();
            return false;
        }
        _contextOwnerThread.store( ThreadUtil::getCurrentThreadID(), std::memory_order_release ); // 초기화가 문맥을 이 스레드에 걸었다 — 다른 스레드는 이 스레드가 놓은 뒤에 건다
        _contextOwnedStartNanos.store( static_cast<uint64>( MonotonicClock::now().count() ), std::memory_order_relaxed );
        _pHDC = contextHandles._pDeviceContext;
        _pHRC = contextHandles._pRenderContext;
        markInitPhase( "context" );

        // opengl32 · libGL 을 직접 열어 함수를 읽는다. 실패하면 0 이다.
        if ( gladLoaderLoadGL() == 0 )
        {
            SW_LOG_WARNING_ID( "OpenGL.GladLoadGLReturnedOpenGLDevice", "gladLoaderLoadGL returned 0, OpenGL device initialization failed" );
            return false;
        }
        markInitPhase( "glad" );
        SW_LOG_INFO_ID( "OpenGL.OpenGLGladLoadedSuccessfully", "OpenGL glad Loaded Successfully." );

        // 쿠킹 변형을 고를 때 묻는 값이다(`supportsTextureFormat` — 아무 스레드에서나 불리므로 컨텍스트가 있는 지금 물어 둔다).
        if ( glad_glGetInternalformativ != nullptr )
        {
            const auto isFormatSupported = []( GLenum internalFormat )
            {
                GLint supported{ GL_FALSE };
                glGetInternalformativ( GL_TEXTURE_2D, internalFormat, GL_INTERNALFORMAT_SUPPORTED, 1, &supported );
                return supported == GL_TRUE;
            };
            _bTextureASTC = isFormatSupported( OpenGLRHIDevice::kCompressedRGBAASTC4x4 ) ? SW_TRUE : SW_FALSE;
            _bTextureETC2 = isFormatSupported( OpenGLRHIDevice::kCompressedRGBA8ETC2EAC ) ? SW_TRUE : SW_FALSE;
        }

        // ZERO_TO_ONE = Direct3D 의 깊이 NDC [0,1]. 클립 원점은 대상마다 달라야 해서 여기서 고정하지 않는다.
        // 오프스크린 FBO 는 UPPER_LEFT(행 순서를 DX 와 맞춤), 기본 프레임버퍼는 LOWER_LEFT(창 표시가 아래에서 위)로
        // OpenGLRHICommandContext::beginRenderPass 가 매 패스 정한다. 여기서는 가능 여부만 확인하고 기본값을 깐다.
        // 이 호출은 선택이 아니다. 빠지면 GL 만 프레임버퍼 원점이 좌하단이라 SceneColor 의 행 순서가 다른 세
        // 백엔드와 반대로 쌓인다. 풀스크린 블릿은 DX 규약(NDC 위쪽 = uv.y 0)을 백엔드 분기 없이 쓰므로 화면과
        // 스크린샷이 통째로 상하 반전된다. 깊이도 [-1,1] 로 남아 [0,1] 을 내보내는 투영이 버퍼의 절반만 쓴다.
        // 가능 여부는 함수 포인터로 본다(`GL_CLIP_CONTROL` 이라는 토큰은 없어 `#ifdef` 로 가리면 블록이 통째로 빠진다). 걸렸는지는 GL 에 되물어 확인한다.
        // 필수 기능이 없으면 정책은 하나다: 경고를 남기고 `DriverUnsupported` 로 물러나 다른 백엔드로 넘어간다(아래 한도 · 유닛 · SPIR-V 와 같다).
        // 로그만 남기고 이어 가면 뒤집힌 화면 · 다른 flat 값 · 틀린 SSBO 읽기를 정상 실행으로 낸다.
        // 같은 자리에서 GL 4.5 직접 상태 접근(DSA) 함수도 확인한다. 이 뒤의 버퍼 · 텍스처 코드는 DSA 를 폴백 없이 쓴다(ARB_clip_control 만 내놓는 4.4 드라이버는 받지 않는다).
        const bool bHasGL45Functions = glad_glClipControl != nullptr && glad_glCreateBuffers != nullptr && glad_glNamedBufferSubData != nullptr && glad_glCopyNamedBufferSubData != nullptr &&
                                       glad_glGetNamedBufferSubData != nullptr && glad_glBindTextureUnit != nullptr && glad_glTextureSubImage3D != nullptr && glad_glDispatchComputeIndirect != nullptr;
        if ( bHasGL45Functions == false )
        {
            SW_LOG_WARNING_ID( "OpenGL.GlClipControlUnavailableNeedsGL", "The OpenGL backend is unusable - GL 4.5 functions (glClipControl, direct state access, glDispatchComputeIndirect) are unavailable (needs GL 4.5)." );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        glClipControl( GL_UPPER_LEFT, GL_ZERO_TO_ONE );
        GLint clipOrigin{ 0 };
        GLint clipDepth{ 0 };
        glGetIntegerv( GL_CLIP_ORIGIN, &clipOrigin );
        glGetIntegerv( GL_CLIP_DEPTH_MODE, &clipDepth );
        if ( clipOrigin != GL_UPPER_LEFT || clipDepth != GL_ZERO_TO_ONE )
        {
            SW_LOG_WARNING_ID( "OpenGL.GlClipControlNotAppliedOrigin", "The OpenGL backend is unusable - glClipControl was not applied (origin %#, depth %#).",
                               static_cast<uint32>( clipOrigin ), static_cast<uint32>( clipDepth ) );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        SW_LOG_INFO_ID( "OpenGL.OpenGLGlClipControlAvailableDepth", "OpenGL glClipControl available - depth fixed to [0,1]. The clip origin is chosen per target (offscreen UPPER_LEFT / default framebuffer LOWER_LEFT)." );

        // GL 오류를 로그로. 드라이버는 디버그 컨텍스트(WGL_CONTEXT_DEBUG_BIT_ARB)에서만 메시지를 만들 의무가 있다.
        // 그 비트는 플랫폼 컨텍스트(WGL · GLX · EGL)가 켠다(`IOpenGLPlatformContext::kDebugContext`). SYNCHRONOUS 라 메시지가 원인 호출 안에서 나온다.
        const bool bDebugOutput = IOpenGLPlatformContext::kDebugContext; // 배포본은 디버그 컨텍스트가 없어 메시지도 없다
        const bool bHasDebugAPI = glad_glDebugMessageCallback != nullptr && glad_glDebugMessageControl != nullptr;
        if ( bDebugOutput && bHasDebugAPI )
        {
            glEnable( GL_DEBUG_OUTPUT );
            glEnable( GL_DEBUG_OUTPUT_SYNCHRONOUS );
            glDebugMessageCallback( &onOpenGLDebugMessage, nullptr );
            glDebugMessageControl( GL_DONT_CARE, GL_DONT_CARE, GL_DEBUG_SEVERITY_NOTIFICATION, 0, nullptr, GL_FALSE );
            SW_LOG_INFO_ID( "OpenGL.OpenGLKHRDebugOutput", "OpenGL KHR_debug output enabled - GL errors appear as error logs (counted in the smoke error count)." );
        }
        else if ( bDebugOutput )
        {
            SW_LOG_WARNING_ID( "OpenGL.GlDebugMessageCallbackUnavailableNeedsGL", "glDebugMessageCallback is unavailable (needs GL 4.3 / KHR_debug) - GL errors will not appear in the log." );
        }

        // 프로보킹 정점은 FIRST 다. GL 기본은 LAST 인데 DirectX · Vulkan 은 FIRST 라, `nointerpolation`
        // 값이 삼각형의 다른 정점에서 온다. 정점마다 다른 flat 값을 넘기면 GL 만 다른 그림을 낸다.
        if ( glad_glProvokingVertex == nullptr )
        {
            SW_LOG_WARNING_ID( "OpenGL.GlProvokingVertexUnavailableNointerpolationValues", "The OpenGL backend is unusable - glProvokingVertex is unavailable (needs GL 3.2)." );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        glProvokingVertex( GL_FIRST_VERTEX_CONVENTION );

        // GPU 메모리 총량 · 남은 양은 벤더 확장에만 있다. 없으면 드라이버 값은 "모름" 이다(queryGPUMemoryBudgetInternal).
        _bNvxMemoryInfo = OpenGLRHIUtil::hasGlExtension( "GL_NVX_gpu_memory_info" ) ? SW_TRUE : SW_FALSE;
        _bAtiMemoryInfo = OpenGLRHIUtil::hasGlExtension( "GL_ATI_meminfo" ) ? SW_TRUE : SW_FALSE;

        // 정점 스테이지의 SSBO 한도를 실제로 물어본다. GL 4.3 스펙이 요구하는 최소값은 0 이다.
        // 정점 셰이더에서 구조버퍼를 읽는 것이 보장된 기능이 아니다. 이 엔진은 정점 셰이더에서
        // 인스턴스(t4) · 가시 목록(t6) · 모프 정점(t7)을 읽으므로, 한도가 그보다 작으면 링크는
        // 통과해도 읽기가 어긋난다. 화면으로는 "기하가 무너진다" 로만 보여서 원인을 짚기 어렵다.
        GLint maxVertexSsbo{ 0 };
        GLint maxComputeSsbo{ 0 };
        GLint maxFragmentSsbo{ 0 };
        GLint maxHullSsbo{ 0 };
        GLint maxDomainSsbo{ 0 };
        GLint maxGeometrySsbo{ 0 };
        glGetIntegerv( GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &maxVertexSsbo );
        glGetIntegerv( GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &maxComputeSsbo );
        glGetIntegerv( GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &maxFragmentSsbo );
        glGetIntegerv( GL_MAX_TESS_CONTROL_SHADER_STORAGE_BLOCKS, &maxHullSsbo );
        glGetIntegerv( GL_MAX_TESS_EVALUATION_SHADER_STORAGE_BLOCKS, &maxDomainSsbo );
        glGetIntegerv( GL_MAX_GEOMETRY_SHADER_STORAGE_BLOCKS, &maxGeometrySsbo );
        SW_LOG_INFO_ID( "OpenGL.OpenGLSSBOLimitsVertex", "OpenGL SSBO limits: vertex %#, hull %#, domain %#, geometry %#, fragment %#, compute %#", static_cast<int32>( maxVertexSsbo ),
                        static_cast<int32>( maxHullSsbo ), static_cast<int32>( maxDomainSsbo ), static_cast<int32>( maxGeometrySsbo ), static_cast<int32>( maxFragmentSsbo ),
                        static_cast<int32>( maxComputeSsbo ) );
        // 네 단계가 셰이더 메시지 링을 쓸 수 있는지다. 한도는 한 단계가 실제로 쓰는 블록 수에 걸린다(https://registry.khronos.org/OpenGL-Refpages/gl4/html/glGet.xhtml) — 정점 단계와 같은 기준을 쓴다.
        const GLint minStageSsbo     = MathUtil::min( MathUtil::min( maxVertexSsbo, maxHullSsbo ), MathUtil::min( maxDomainSsbo, maxGeometrySsbo ) );
        _bVertexPipelineShaderWrites = minStageSsbo >= static_cast<GLint>( shaderslot::kSRVSlotCount ) ? SW_TRUE : SW_FALSE;
        if ( maxVertexSsbo < static_cast<GLint>( shaderslot::kSRVSlotCount ) )
        {
            SW_LOG_WARNING_ID( "OpenGL.VertexStageSSBOLimit", "The OpenGL backend is unusable - the vertex stage SSBO limit (%#) is smaller than the SRV slot count (%#).",
                               static_cast<int32>( maxVertexSsbo ), shaderslot::kSRVSlotCount );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        // 결합 유닛은 엔진 칸 끝(머티리얼 t16..t31 위 엔진 t32..)까지, 프래그먼트 유닛은 한 셰이더의 샘플러 예산(머티리얼 + 쓰는 엔진 칸)만큼 있어야 한다.
        // 유닛이 모자라면 큰 번호의 텍스처가 조용히 흰색이 되거나 링크가 지므로 이 백엔드를 쓰지 않는다(판정은 ShaderBindingValidator::validateTextureUnits 하나).
        // 상수 버퍼 페이지 구간(256 B 배수 — 감사 R-4)을 glBindBufferRange 로 건다. 정렬이 그보다 크면 머티리얼을 걸 수 없어 이 백엔드를 쓰지 않는다.
        GLint uniformOffsetAlignment{ 0 };
        glGetIntegerv( GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &uniformOffsetAlignment );
        if ( uniformOffsetAlignment <= 0 || constant::render::kConstantBufferAlignment % static_cast<uint32>( uniformOffsetAlignment ) != 0 )
        {
            SW_LOG_WARNING_ID( "OpenGL.UniformOffsetAlignmentUnsupported", "The OpenGL backend is unusable - GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT %# does not divide %#.",
                               static_cast<int32>( uniformOffsetAlignment ), constant::render::kConstantBufferAlignment );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        // 팩터리 입구가 견주는 한도(`RHIDeviceLimits`)다. 블록 크기는 GLint64 질의다(https://registry.khronos.org/OpenGL-Refpages/gl4/html/glGet.xhtml).
        GLint64 maxUniformBlockBytes{ 0 };
        GLint64 maxStorageBlockBytes{ 0 };
        GLint   maxComputeSharedBytes{ 0 };
        GLint   maxTextureSize{ 0 };
        GLint   maxCubeTextureSize{ 0 };
        GLint   maxArrayLayers{ 0 };
        glGetInteger64v( GL_MAX_UNIFORM_BLOCK_SIZE, &maxUniformBlockBytes );
        glGetInteger64v( GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxStorageBlockBytes );
        glGetIntegerv( GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &maxComputeSharedBytes );
        glGetIntegerv( GL_MAX_TEXTURE_SIZE, &maxTextureSize );
        glGetIntegerv( GL_MAX_CUBE_MAP_TEXTURE_SIZE, &maxCubeTextureSize );
        glGetIntegerv( GL_MAX_ARRAY_TEXTURE_LAYERS, &maxArrayLayers );
        constexpr GLint64 kUInt32Max               = static_cast<GLint64>( std::numeric_limits<uint32>::max() );
        _deviceLimits._maxConstantBufferBytes      = static_cast<uint32>( MathUtil::clamp( maxUniformBlockBytes, GLint64{ 0 }, kUInt32Max ) );
        _deviceLimits._maxStorageBufferBytes       = static_cast<uint32>( MathUtil::clamp( maxStorageBlockBytes, GLint64{ 0 }, kUInt32Max ) );
        _deviceLimits._maxComputeSharedMemoryBytes = static_cast<uint32>( MathUtil::max( maxComputeSharedBytes, 0 ) );
        _deviceLimits._maxTextureDimension2D       = static_cast<uint32>( MathUtil::max( MathUtil::min( maxTextureSize, maxCubeTextureSize ), 0 ) );
        _deviceLimits._maxTextureArrayLayers       = static_cast<uint32>( MathUtil::max( maxArrayLayers, 0 ) );
        if ( const utf8* const pBelowFloor = _deviceLimits.findBelowFloor() )
        {
            SW_LOG_WARNING_ID( "OpenGL.DeviceLimitBelowFloor", "The OpenGL backend is unusable - %# is below the renderer's floor (RHIDeviceLimits)", pBelowFloor );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        GLint maxFragmentTextureUnit{ 0 };
        GLint maxCombinedTextureUnit{ 0 };
        glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, &maxFragmentTextureUnit );
        glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &maxCombinedTextureUnit );
        const shaderslot::gl::TextureUnitCheck unitCheck = ShaderBindingValidator::validateTextureUnits( maxFragmentTextureUnit, maxCombinedTextureUnit );
        if ( unitCheck == shaderslot::gl::TextureUnitCheck::Combined )
        {
            SW_LOG_WARNING_ID( "OpenGL.OpenGLBackendUnusableCombined", "The OpenGL backend is unusable - %# combined texture units, but engine texture slots need %#.",
                               static_cast<int32>( maxCombinedTextureUnit ), shaderslot::gl::kCombinedTextureUnitCount );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        if ( unitCheck == shaderslot::gl::TextureUnitCheck::Fragment )
        {
            SW_LOG_WARNING_ID( "OpenGL.OpenGLBackendUnusableFragment", "The OpenGL backend is unusable - %# fragment texture units, but a fragment shader may use %# (material + engine texture slots).",
                               static_cast<int32>( maxFragmentTextureUnit ), shaderslot::gl::kFragmentTextureUnitBudget );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }

        loadCore46Extensions();

        // 이 백엔드는 셰이더를 SPIR-V 로만 올린다(DXC → SPIR-V → glSpecializeShader). ARB_gl_spirv 가
        // 없으면 PSO 를 단 하나도 만들지 못해 "초기화는 성공했는데 화면이 텅 비는" 상태가 된다.
        // 그대로 두면 부르는 쪽이 이 백엔드를 멀쩡한 것으로 믿고 계속 쓴다. 여기서 실패로 끊어야
        // initialize 가 false 를 반환해 부르는 쪽(RHI · 테스트)이 이 백엔드를 쓸 수 없다는 것을 안다.
        if ( glad_glShaderBinary == nullptr || glad_glSpecializeShader == nullptr )
        {
            SW_LOG_WARNING_ID( "OpenGL.OpenGLBackendUnusableGL", "The OpenGL backend is unusable - GL_ARB_gl_spirv is missing (glShaderBinary/glSpecializeShader are null)." );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }

        // COHERENT 라 업로드에 복사한 바이트는 뒤에 낸 GL 명령에 보이고, 되읽기는 펜스가 신호한 뒤 GPU 가 쓴 바이트가 매핑에 보인다(flush · glMemoryBarrier 가 필요 없다).
        if ( initializeTransferRing( _stagingRing, deviceDesc._stagingRingBytes, deviceDesc._stagingDedicatedMaxBytes, GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT,
                                     "_rhi._stagingRingMegabytes" ) == false )
            return false;
        if ( initializeTransferRing( _readbackRing, deviceDesc._readbackRingBytes, deviceDesc._stagingDedicatedMaxBytes, GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT,
                                     "_rhi._readbackRingMegabytes" ) == false )
        {
            shutdownTransferRing( _stagingRing ); // _bInitialized 전이라 shutdownInternal 이 링을 지우지 않는다
            return false;
        }

        _bInitialized = SW_TRUE;

        {
            glGenVertexArrays( 1, &_vao ); // 빈 VAO — 정점 입력이 없는 셰이더의 드로우

            glGenVertexArrays( 1, &_meshVao ); // 속성은 드로우 때 PSO 의 형식 표대로 켠다 — 사본과 다른 칸만(bindVertexInputsForDraw)
            _meshVaoAttribShadow.reset();

            GLuint defaultTexture{ 0 };
            glGenTextures( 1, &defaultTexture );
            glBindTexture( GL_TEXTURE_2D, defaultTexture );
            const uint32 whitePixel = 0xFFFFFFFF;
            glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &whitePixel );
            glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
            glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
            glBindTexture( GL_TEXTURE_2D, 0 );
            _defaultTexture = defaultTexture;

            // 유닛에 거는 샘플러 셋도 정적 샘플러 서술 표(RHIStaticSamplerDesc)에서 필터 · 주소를 읽는다. GL 만 정하는 것은 축소 필터의 밉 모드다.
            constexpr auto kArrMagFilter    = EnumArray<RHISamplerFilter, GLint>::makeKeyed( {
                {      RHISamplerFilter::Point, GL_NEAREST},
                {     RHISamplerFilter::Linear,  GL_LINEAR},
                {RHISamplerFilter::Anisotropic,  GL_LINEAR},
            } );
            constexpr auto kArrMipMinFilter = EnumArray<RHISamplerFilter, GLint>::makeKeyed( {
                {      RHISamplerFilter::Point, GL_NEAREST_MIPMAP_NEAREST},
                {     RHISamplerFilter::Linear,   GL_LINEAR_MIPMAP_LINEAR},
                {RHISamplerFilter::Anisotropic,   GL_LINEAR_MIPMAP_LINEAR},
            } );
            constexpr auto kArrAddress      = EnumArray<RHISamplerAddress, GLint>::makeKeyed( {
                {  RHISamplerAddress::Wrap,          GL_REPEAT},
                { RHISamplerAddress::Clamp,   GL_CLAMP_TO_EDGE},
                {RHISamplerAddress::Mirror, GL_MIRRORED_REPEAT},
                {RHISamplerAddress::Border, GL_CLAMP_TO_BORDER},
            } );
            const auto     createSampler    = [&]( const RHIStaticSamplerDesc& samplerDesc, bool bMipFilter )
            {
                GLuint sampler{ 0 };
                glGenSamplers( 1, &sampler );
                glSamplerParameteri( sampler, GL_TEXTURE_MIN_FILTER, bMipFilter ? kArrMipMinFilter[samplerDesc._filter] : kArrMagFilter[samplerDesc._filter] );
                glSamplerParameteri( sampler, GL_TEXTURE_MAG_FILTER, kArrMagFilter[samplerDesc._filter] );
                glSamplerParameteri( sampler, GL_TEXTURE_WRAP_S, kArrAddress[samplerDesc._address] );
                glSamplerParameteri( sampler, GL_TEXTURE_WRAP_T, kArrAddress[samplerDesc._address] );
                glSamplerParameteri( sampler, GL_TEXTURE_COMPARE_MODE, GL_NONE );
                return sampler;
            };
            // 세 칸 모두 이방성 · 비교가 아니다. 이방성은 확장 질의가, 비교는 깊이 비교 모드가 따로 필요해 여기서 받지 않는다.
            constexpr const RHIStaticSamplerDesc& kMaterialSamplerDesc = RHIStaticSamplerDesc::get( shaderslot::kMaterialTextureSampler );
            constexpr const RHIStaticSamplerDesc& kEngineSamplerDesc   = RHIStaticSamplerDesc::get( shaderslot::kEngineTextureSampler );
            static_assert( kMaterialSamplerDesc._filter != RHISamplerFilter::Anisotropic && kMaterialSamplerDesc._bCompare == 0 && kEngineSamplerDesc._filter != RHISamplerFilter::Anisotropic &&
                               kEngineSamplerDesc._bCompare == 0,
                           "GL 유닛 샘플러는 이방성 · 비교 칸을 받지 않는다" );
            // 기본 유닛(엔진 · 머티리얼 칸 밖)은 최근접 · 클램프다.
            const GLuint defaultSampler = createSampler( kArrStaticSamplerDesc[StaticSampler::PointClamp], false );
            // 머티리얼 텍스처 유닛(t16..t31)은 다른 백엔드와 같은 머티리얼 샘플러로 읽는다(DX12 · Vulkan 정적 샘플러, DX11 슬롯 결합 샘플러).
            // 기본 샘플러로 두면 확대한 텍스처가 계단이 된다. 밉은 섞는다(glTexStorage2D 가 할당한 밉 수까지라 완전한 텍스처다).
            const GLuint materialSampler = createSampler( kMaterialSamplerDesc, true );
            // 엔진 텍스처 유닛(풀스크린 입력 · G버퍼 · 깊이 · 그림자 맵 · 쿠키 · 노출)은 네이티브 bindless 의 Bindless::sampleIndex 가 고르는 샘플러와 같아야
            // 블룸의 반 텍셀 탭이 같은 텍셀 넷을 섞는다. 렌더 타깃은 밉이 하나라 밉 모드를 두지 않는다.
            const GLuint engineSampler = createSampler( kEngineSamplerDesc, false );
            for ( uint32 unit = 0; unit < shaderslot::gl::kCombinedTextureUnitCount; ++unit )
            {
                const bool bMaterialUnit = ( shaderslot::kMaterialTexture0 <= unit && unit < shaderslot::kMaterialTexture0 + shaderslot::kMaterialTextureCount );
                // 엔진 텍스처 칸의 GL 유닛은 레지스터 번호 그대로다(t32..).
                const bool bEngineUnit = ( shaderslot::kEngineTexture0 <= unit && unit < shaderslot::kEngineTexture0 + shaderslot::kEngineTextureCount );
                glBindTextureUnit( unit, defaultTexture );
                if ( bMaterialUnit )
                    glBindSampler( unit, materialSampler );
                else if ( bEngineUnit )
                    glBindSampler( unit, engineSampler );
                else
                    glBindSampler( unit, defaultSampler );
            }
            _defaultSampler  = defaultSampler;
            _materialSampler = materialSampler;
            _engineSampler   = engineSampler;
        }

        _frameStreamContext = sw::make_unique<OpenGLRHICommandContext>( this, false );

        SW_LOG_INFO_ID( "OpenGL.OpenGLRHIBackendDevice", "OpenGL RHI Backend Device Active (DirectX Coordinate System & Top-Left UV Texture Space Configured)" );
        // GL 은 어댑터를 고르지 않는다(드라이버 · 실행 파일 내보내기가 정한다) — 어느 GPU 에서 도는지 남긴다(DX 의 AdapterSelected 자리, 제조사마다 그림이 다를 때 가른다).
        SW_LOG_INFO_ID( "OpenGL.AdapterSelected", "OpenGL renderer: %# (%#)", reinterpret_cast<const char*>( glGetString( GL_RENDERER ) ),
                        reinterpret_cast<const char*>( glGetString( GL_VENDOR ) ) );
        _programCache.initialize( deviceDesc._pipelineCacheSaveInterval );
        return true;
    }

    void OpenGLRHIDevice::loadCore46Extensions()
    {
        GLint extensionCount{ 0 };
        glGetIntegerv( GL_NUM_EXTENSIONS, &extensionCount );
        for ( GLint index = 0; index < extensionCount; ++index )
        {
            const string_view extension{ reinterpret_cast<const char*>( glGetStringi( GL_EXTENSIONS, static_cast<GLuint>( index ) ) ) };
            if ( extension == "GL_ARB_gl_spirv" && glad_glSpecializeShader == nullptr )
            {
                glad_glSpecializeShader = reinterpret_cast<PFNGLSPECIALIZESHADERPROC>( _platformContext->findProc( "glSpecializeShaderARB" ) );
            }
            else if ( extension == "GL_ARB_indirect_parameters" && glad_glMultiDrawArraysIndirectCount == nullptr )
            {
                glad_glMultiDrawArraysIndirectCount   = reinterpret_cast<PFNGLMULTIDRAWARRAYSINDIRECTCOUNTPROC>( _platformContext->findProc( "glMultiDrawArraysIndirectCountARB" ) );
                glad_glMultiDrawElementsIndirectCount = reinterpret_cast<PFNGLMULTIDRAWELEMENTSINDIRECTCOUNTPROC>( _platformContext->findProc( "glMultiDrawElementsIndirectCountARB" ) );
            }
            else if ( extension == "GL_KHR_shader_subgroup" )
            {
                // ARB_gl_spirv 가 받는 SPIR-V 서브그룹 능력은 이 확장의 질의가 정한다(https://registry.khronos.org/OpenGL/extensions/KHR/KHR_shader_subgroup.txt).
                // glad 헤더가 확장 토큰을 싣지 않아 사양의 값을 적는다.
                constexpr GLenum kSubgroupSupportedStages   = 0x9533;                  // GL_SUBGROUP_SUPPORTED_STAGES_KHR
                constexpr GLenum kSubgroupSupportedFeatures = 0x9534;                  // GL_SUBGROUP_SUPPORTED_FEATURES_KHR
                constexpr GLint  kWaveFeatures              = 0x00000001 | 0x00000008; // SUBGROUP_FEATURE_BASIC_BIT_KHR | SUBGROUP_FEATURE_BALLOT_BIT_KHR
                GLint            stages{ 0 };
                GLint            features{ 0 };
                glGetIntegerv( kSubgroupSupportedStages, &stages );
                glGetIntegerv( kSubgroupSupportedFeatures, &features );
                _bWaveOperations = ( stages & GL_COMPUTE_SHADER_BIT ) != 0 && ( features & kWaveFeatures ) == kWaveFeatures ? SW_TRUE : SW_FALSE;
            }
        }
    }

    RHICapabilities OpenGLRHIDevice::getCapabilities() const
    {
        RHICapabilities caps = RHIAvailability::getStaticCapabilities( RHIBackend::OpenGL );
        // glBlitFramebuffer 는 읽기 · 쓰기 버퍼의 정규화 형식이 달라도 옮긴다(정수 · 부동소수 섞임만 오류).
        caps._bBlitChannelSwizzle = SW_TRUE;
        // 4.6 코어 함수이고, 4.5 컨텍스트는 ARB_indirect_parameters 로 얻는다(`loadCore46Extensions`). 둘 다 없으면 drawCount 를 상한으로 그린다.
        caps._bDrawIndirectCount          = glad_glMultiDrawElementsIndirectCount != nullptr && glad_glMultiDrawArraysIndirectCount != nullptr ? SW_TRUE : SW_FALSE;
        caps._bWaveOperations             = _bWaveOperations;
        caps._bVertexPipelineShaderWrites = _bVertexPipelineShaderWrites;
        caps._limits                      = _deviceLimits; // 기동 질의 값 — 문맥 없는 스레드도 읽는다
        return caps;
    }

    bool OpenGLRHIDevice::initializeTransferRing( OpenGLTransferRing& ring, uint64 capacityBytes, uint64 dedicatedMaxBytes, uint32 mapFlags, const utf8* pSettingName )
    {
        if ( capacityBytes == 0 )
        {
            SW_LOG_ERROR_ID( "OpenGL.OpenGLBackendNeedsTransferRing", "The OpenGL backend needs a transfer ring capacity (%# must be positive)", pSettingName );
            return false;
        }
        // 영속 매핑(glBufferStorage + GL_MAP_PERSISTENT_BIT)은 GL 4.4 코어다(glad 는 4.4 미만 컨텍스트에서 이 포인터를 채우지 않는다). 없으면 링을 두지 않고
        // 그 방향 전송을 모두 Rejected 로 돌려준다 — 클라이언트 메모리에서 바로 올리거나 컨텍스트를 쥔 채 동기로 읽는 두 번째 경로를 두지 않는다.
        if ( glad_glBufferStorage == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.OpenGLARBBufferStorage", "OpenGL 4.4 (ARB_buffer_storage) is unavailable - there is no transfer ring (%#) and every transfer through it is rejected", pSettingName );
            return true;
        }

        ring._pMapped = createPersistentRingBuffer( capacityBytes, mapFlags, ring._buffer );
        if ( ring._pMapped == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.OpenGLTransferRingBytes", "The OpenGL transfer ring (%# bytes) could not be created or mapped (%#)", capacityBytes, pSettingName );
            return false;
        }
        ring._mapFlags = mapFlags;
        ring._allocator.initialize( capacityBytes, kTransferRingAlignmentBytes, dedicatedMaxBytes );
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( &ring ), RHIMemoryType::Staging, capacityBytes );
        return true;
    }

    uint8* OpenGLRHIDevice::createPersistentRingBuffer( uint64 capacityBytes, uint32 mapFlags, uint32& outBuffer )
    {
        outBuffer = 0;
        GLuint name{ 0 };
        glGenBuffers( 1, &name );
        if ( name == 0 )
            return nullptr;
        // GL_COPY_WRITE_BUFFER 로 만들어 다른 바인딩을 건드리지 않는다.
        glBindBuffer( GL_COPY_WRITE_BUFFER, name );
        glBufferStorage( GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>( capacityBytes ), nullptr, mapFlags );
        void* pMapped = glMapBufferRange( GL_COPY_WRITE_BUFFER, 0, static_cast<GLsizeiptr>( capacityBytes ), mapFlags );
        glBindBuffer( GL_COPY_WRITE_BUFFER, 0 );
        if ( pMapped == nullptr )
        {
            glDeleteBuffers( 1, &name );
            return nullptr;
        }
        outBuffer = name;
        return static_cast<uint8*>( pMapped );
    }

    void OpenGLRHIDevice::shutdownTransferRing( OpenGLTransferRing& ring )
    {
        if ( ring._buffer == 0 )
            return;
        // 매핑된 버퍼를 지우면 매핑도 풀린다. 전송은 waitIdle(종료 2단계)이 모두 끝냈다.
        deleteDedicatedBuffer( ring._dedicated );
        GLuint name = ring._buffer;
        glDeleteBuffers( 1, &name );
        getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( &ring ) );
        ring._allocator.shutdown();
        ring._buffer  = 0;
        ring._pMapped = nullptr;
    }

    void OpenGLRHIDevice::detachCommandRecordingInternal()
    {
        _frameStreamContext.reset();
    }

    // 길이 유지(긴 함수 정리 기준): 생성의 역순으로 놓는 해제 목록이라 나누지 않는다.
    void OpenGLRHIDevice::shutdownInternal()
    {
        if ( _bInitialized == SW_FALSE )
            return;

        // GL 자원을 지우기 전에 컨텍스트를 되찾는다 (플랫폼이 필요 없으면 아무것도 하지 않는다).
        if ( _platformContext != nullptr )
            _platformContext->rebindForFrame();
        for ( const SwapChain* const pWindow : _windowSwapChains.collectOwned() )
        {
            if ( _platformContext != nullptr )
                _platformContext->destroyWindowSurface( pWindow->getSurface() );
        }
        _windowSwapChains.clear();
        _pCurrentSwapChain = &_swapChain;

        // 프레임 펜스는 `waitIdleInternal`(종료 2단계)이 이미 놓았다. 다시 세우는 디바이스가 이어받지 않도록 번호만 처음으로 돌린다.
        _frameFenceRing.reset();

        if ( _defaultSampler != 0 )
        {
            for ( uint32 unit = 0; unit < shaderslot::gl::kCombinedTextureUnitCount; ++unit )
            {
                glBindSampler( unit, 0 );
                glBindTextureUnit( unit, 0 );
            }
        }
        for ( uint32* pSampler : { &_defaultSampler, &_materialSampler, &_engineSampler } )
        {
            if ( *pSampler != 0 )
            {
                glDeleteSamplers( 1, pSampler );
                *pSampler = 0;
            }
        }
        if ( _defaultTexture != 0 )
        {
            glDeleteTextures( 1, &_defaultTexture );
            _defaultTexture = 0;
        }
        if ( _vao != 0 )
        {
            glDeleteVertexArrays( 1, &_vao );
            _vao = 0;
        }
        if ( _meshVao != 0 )
        {
            glDeleteVertexArrays( 1, &_meshVao );
            _meshVaoAttribShadow.reset();
            _meshVao = 0;
        }
        {
            // 아직 만들지 않은 버퍼는 GL 이름이 없다. 지울 것도 없으니 대기열만 버린다.
            scoped_lock<mutex> lock{ _pendingBufferMutex };
            _listPendingBufferCreate.clear();
            _pendingBufferCount.store( 0, std::memory_order_relaxed );
        }
        _gpuBuffers.forEach( []( OpenGLBufferRecord& record )
        {
            if ( record._glName != 0 )
            {
                GLuint glName = record._glName;
                glDeleteBuffers( 1, &glName );
                record._glName = 0;
            }
        } );
        logShutdownPhase( "buffers" );
        _recordingState = OpenGLRecordingState{};
        _programCache.shutdown();
        logShutdownPhase( "pipelineCache" );
        {
            unique_lock<RHIBindlessMutex> lock{ _bindless._mutex };
            _bindless._buffer.clear();
            _bindless._uav.clear();
            _bindless._texture.clear();
        }

        _pipelineStates.forEach( []( OpenGLPipelineStateRecord& pso )
        {
            if ( pso._program != 0 )
            {
                glDeleteProgram( pso._program );
                pso._program = 0;
            }
        } );
        _pipelineStates.clear();
        logShutdownPhase( "pipelines" );
        _gpuBuffers.clear(); // GL 이름은 위에서 지웠다

        _gpuTextures.forEach( []( OpenGLTextureRecord& record )
        {
            if ( record._texture != 0 )
            {
                glDeleteTextures( 1, &record._texture );
                record._texture = 0;
            }
            if ( record._fbo != 0 )
            {
                glDeleteFramebuffers( 1, &record._fbo );
                record._fbo = 0;
            }
        } );
        _gpuTextures.clear();
        logShutdownPhase( "textures" );

        for ( auto& [key, fbo] : _mapCompositeFbo )
        {
            if ( fbo != 0 )
            {
                GLuint glFbo = fbo;
                glDeleteFramebuffers( 1, &glFbo );
            }
        }
        _mapCompositeFbo.clear();
        rebuildRotatedBackBuffer( RHISurfaceRotation{} ); // 놓기만 한다

        for ( uint32& ubo : _arrRootConstantUbo )
        {
            if ( ubo != 0 )
                glDeleteBuffers( 1, &ubo );
            ubo = 0;
        }
        shutdownTransferRing( _stagingRing );
        // 가져가지 않은 읽기의 구간을 링보다 먼저 놓는다 — 표가 할당기보다 앞에 선언돼 소멸자 차례로는 할당기가 먼저 사라진다.
        _readbackTable.clear();
        shutdownTransferRing( _readbackRing );
        logShutdownPhase( "transfers" );

        if ( _platformContext != nullptr )
        {
            _platformContext->destroy();
            _platformContext.reset();
        }
        _pHDC = nullptr;
        _pHRC = nullptr;

        _bInitialized = SW_FALSE;
        SW_LOG_INFO_ID( "OpenGL.OpenGLRHIDeviceShutdown", "OpenGL RHI Device Shutdown cleanly." );
    }

    bool OpenGLRHIDevice::resizeInternal( RHILogicalExtent extent )
    {
        // 기본 프레임버퍼는 창 크기 그대로다. 강제 회전이면 백버퍼는 돌린 크기의 FBO 이고 창은 표시 앞에 그것을 늘려 받는다.
        const RHISurfaceRotation rotation{ getForcedSurfaceTransform(), extent };
        _swapChain.setRotation( rotation );
        rebuildRotatedBackBuffer( rotation );
        if ( _platformContext != nullptr )
            _platformContext->resize( extent._width, extent._height );
        glViewport( 0, 0, static_cast<GLsizei>( extent._width ), static_cast<GLsizei>( extent._height ) );
        SW_LOG_TRACE_ID( "OpenGL.OpenGLRHIResized", "OpenGL RHI Resized to %#×%#", extent._width, extent._height );
        return true;
    }

    void OpenGLRHIDevice::rebuildRotatedBackBuffer( const RHISurfaceRotation& rotation )
    {
        if ( _rotatedBackBufferFbo != 0 )
        {
            GLuint fbo = _rotatedBackBufferFbo;
            glDeleteFramebuffers( 1, &fbo );
            _rotatedBackBufferFbo = 0;
        }
        if ( _rotatedBackBufferColor != 0 )
        {
            GLuint color = _rotatedBackBufferColor;
            glDeleteRenderbuffers( 1, &color );
            _rotatedBackBufferColor = 0;
        }
        const RHIPhysicalExtent image       = rotation.getPhysicalExtent();
        const bool              bEmptyImage = image._width == 0 || image._height == 0;
        if ( rotation.isIdentity() || bEmptyImage )
            return;
        // 백버퍼 형식은 계약값 R8G8B8A8_UNORM 이다(GL 은 다른 형식을 채택하지 않는다, `getBackBufferFormat`).
        GLuint color{ 0 };
        glGenRenderbuffers( 1, &color );
        glBindRenderbuffer( GL_RENDERBUFFER, color );
        glRenderbufferStorage( GL_RENDERBUFFER, GL_RGBA8, static_cast<GLsizei>( image._width ), static_cast<GLsizei>( image._height ) );
        glBindRenderbuffer( GL_RENDERBUFFER, 0 );
        GLuint fbo{ 0 };
        glGenFramebuffers( 1, &fbo );
        glBindFramebuffer( GL_FRAMEBUFFER, fbo );
        glFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color );
        const GLenum status = glCheckFramebufferStatus( GL_FRAMEBUFFER );
        glBindFramebuffer( GL_FRAMEBUFFER, 0 );
        _rotatedBackBufferColor = color;
        _rotatedBackBufferFbo   = fbo;
        // 창의 기본 프레임버퍼로 대신 그리면 돌린 크기의 뷰포트가 창 밖으로 잘린다. 대신하지 않고 멈춘다.
        if ( status != GL_FRAMEBUFFER_COMPLETE )
            FatalFormat::reportFatalError( "GL rotated back buffer framebuffer %#x%# is incomplete (status %#)", image._width, image._height, static_cast<uint32>( status ) );
    }

    void OpenGLRHIDevice::presentRotatedBackBuffer()
    {
        if ( _rotatedBackBufferFbo == 0 )
            return;
        // FBO 는 0 행이 위(UPPER_LEFT, beginRenderPass)이고 창은 0 행이 아래라 y 를 뒤집어 옮긴다. 크기가 달라 늘리므로 LINEAR 다.
        // https://registry.khronos.org/OpenGL-Refpages/gl4/html/glBlitFramebuffer.xhtml (뒤집힌 좌표 쌍은 그 축을 뒤집고, 크기가 다르면 filter 로 늘린다)
        const RHIPhysicalExtent image  = _swapChain.getImageExtent();
        const RHILogicalExtent  window = _swapChain.getLogicalExtent();
        glDisable( GL_SCISSOR_TEST );
        _recordingState._bScissorEnabled = SW_FALSE;
        glBindFramebuffer( GL_READ_FRAMEBUFFER, _rotatedBackBufferFbo );
        glBindFramebuffer( GL_DRAW_FRAMEBUFFER, 0 );
        glBlitFramebuffer( 0, 0, static_cast<GLint>( image._width ), static_cast<GLint>( image._height ), 0, static_cast<GLint>( window._height ), static_cast<GLint>( window._width ), 0,
                           GL_COLOR_BUFFER_BIT, GL_LINEAR );
        glBindFramebuffer( GL_FRAMEBUFFER, 0 );
    }

    OpenGLRHIDevice::ContextAcquireResult OpenGLRHIDevice::tryMakeCurrentAndRecordOwner()
    {
        // 먼저 주인 칸을 잡고 건다 — 다른 스레드가 쥔 문맥에 거는 것은 WGL · EGL 은 실패 반환이지만 GLX 는 X 오류(BadAccess)라 Xlib 기본 처리기가 프로세스를 끝낸다.
        // https://registry.khronos.org/OpenGL-Refpages/gl2.1/xhtml/glXMakeCurrent.xml ("BadAccess is generated if ctx was current to another thread")
        const thread::id thisThread = ThreadUtil::getCurrentThreadID();
        thread::id       owner      = _contextOwnerThread.load( std::memory_order_acquire );
        const bool       bHeldHere  = owner == thisThread;
        owner                       = thread::id{};
        if ( bHeldHere == false && _contextOwnerThread.compare_exchange_strong( owner, thisThread, std::memory_order_acq_rel ) == false )
            return ContextAcquireResult::HeldElsewhere;
        // 이 스레드에 이미 창이 걸려 있으면 다시 걸지 않는다 — 다시 걸면 메인 창이 걸리는데 기록(`_pCurrentSwapChain`)은 다른 창이라, 그 창의 다음 백버퍼 패스가
        // `bindSwapChain` 의 지름길을 타고 메인 창에 그린다. 창을 바꾸는 길은 `bindSwapChain` 하나다.
        if ( bHeldHere && _pCurrentSwapChain != nullptr )
            return ContextAcquireResult::Acquired;
        if ( _platformContext->makeCurrent() == false )
        {
            if ( bHeldHere == false )
            {
                _contextOwnerThread.store( thread::id{}, std::memory_order_release );
                _contextReleased.notifyAll(); // 이 시도 동안 주인 칸을 보고 잠든 스레드가 있을 수 있다
            }
            return ContextAcquireResult::PlatformRefused;
        }
        _pCurrentSwapChain = &_swapChain; // 플랫폼 `makeCurrent` 는 메인 창 표면에 건다
        _contextOwnedStartNanos.store( static_cast<uint64>( MonotonicClock::now().count() ), std::memory_order_relaxed );
        return ContextAcquireResult::Acquired;
    }

    bool OpenGLRHIDevice::bindGraphicsContext()
    {
        // 렌더 워커 · 자원 생성 가드(ScopedContext)는 프레임 끝 · 생성 끝에 놓는다. 한 번만 시도하면 그 짧은 사이에 진 쪽이 [Error] 를 남기고
        // 그 프레임의 GL 호출을 모두 잃는다 — 기다리는 쪽과 같은 시한으로 기다린다.
        return bindGraphicsContextBlocking( kContextAcquireTimeout );
    }

    bool OpenGLRHIDevice::bindGraphicsContextBlocking( Duration timeout )
    {
        if ( _bInitialized == SW_FALSE || _platformContext == nullptr )
            return false;

        // 경합이 없을 때의 정상 경로다. 대개 여기서 끝난다.
        if ( tryMakeCurrentAndRecordOwner() == ContextAcquireResult::Acquired )
            return true;

        // 렌더 워커가 프레임 끝마다 놓는다(`unbindGraphicsContext` 가 깨운다). 조용히 다시 집는다. 시도마다 로그를 남기면 정상
        // 경합이 오류로 보인다(-gl -EnableEditor 의 ERROR_BUSY 가 그런 정상 경합이다).
        const Deadline deadline = Deadline::after( ClockReference::realTime(), timeout );
        while ( true )
        {
            // 세대를 먼저 읽고 다시 집어 본다 — 그 뒤에 주인이 놓으면 세대가 올라 아래 대기가 바로 돌아온다.
            uint32                     epoch     = _contextReleased.prepareWait();
            const ContextAcquireResult result    = tryMakeCurrentAndRecordOwner();
            const Duration             remaining = deadline.getRemaining();
            if ( result == ContextAcquireResult::Acquired || remaining <= Duration::zero() )
            {
                _contextReleased.cancelWait();
                if ( result == ContextAcquireResult::Acquired )
                    return true;
                break;
            }
            uint32 waitMilli = static_cast<uint32>( remaining.toWaitMilliseconds() ); // 남은 것이 양수라 1 이상이다(0 은 무제한)
            if ( result == ContextAcquireResult::PlatformRefused )
            {
                // 플랫폼의 거절이 풀렸다는 사건은 없다 — 1 ms 물러난다. 위 시도가 주인 칸을 놓으며 세대를 올렸으니 다시 읽어야 잠든다.
                _contextReleased.cancelWait();
                epoch     = _contextReleased.prepareWait();
                waitMilli = 1;
            }
            _contextReleased.commitWait( epoch, waitMilli );
        }

        // 누가 쥐었는지 적는다 — 렌더 스레드인지(드레인 등록 때 받은 id) 다른 스레드인지, 얼마나 오래인지.
        const thread::id owner      = _contextOwnerThread.load( std::memory_order_relaxed );
        const uint64     nowNanos   = static_cast<uint64>( MonotonicClock::now().count() );
        const uint64     sinceNanos = _contextOwnedStartNanos.load( std::memory_order_relaxed );
        const uint64     heldMs     = nowNanos > sinceNanos ? ( nowNanos - sinceNanos ) / static_cast<uint64>( constant::time::kNanosecondsPerMillisecond ) : 0ull;
        const bool       bRtOwner   = owner == _renderThreadLink.getThreadID() && owner != thread::id{};
        SW_LOG_ERROR_ID( "OpenGL.GLContextNotAcquired", "GL context not acquired in %# ms - held by thread %# (%#) for %# ms; GL calls on this thread are dropped", timeout.toMilliseconds(),
                         ThreadUtil::getThreadNumber( owner ), bRtOwner ? "render thread" : "not the render thread", heldMs );
        return false;
    }

    bool OpenGLRHIDevice::isGraphicsContextCurrent() const
    {
        if ( _bInitialized == SW_FALSE || _platformContext == nullptr )
            return false;
        return _platformContext->isCurrent();
    }

    void OpenGLRHIDevice::unbindGraphicsContext()
    {
        if ( _bInitialized == SW_FALSE || _platformContext == nullptr )
            return;
        // 쥔 스레드만 놓는다. 놓은 뒤에 주인 칸을 비운다 — 먼저 비우면 그 사이 다른 스레드가 아직 걸린 문맥에 건다.
        if ( _contextOwnerThread.load( std::memory_order_acquire ) != ThreadUtil::getCurrentThreadID() )
            return;
        _platformContext->clearCurrent();
        _pCurrentSwapChain = nullptr; // 걸린 창이 없다 — 다음 주인이 걸 때 다시 적는다
        _contextOwnerThread.store( thread::id{}, std::memory_order_release );
        _contextReleased.notifyAll(); // 문맥을 기다리며 잠든 스레드를 깨운다(없으면 원자 변수 하나를 읽고 끝난다)
    }

    uint32 OpenGLRHIDevice::getTimestampSlotCount() const
    {
        return isTimestampActive() ? constant::render::kMaxGPUTimestampSlot : 0u;
    }

    bool OpenGLRHIDevice::readGPUClockNanos( int64& outGPUNanos )
    {
        outGPUNanos = 0;
        // GL_TIMESTAMP 는 기다리지 않고 지금 GPU 시계(나노초, 쿼리 타임스탬프와 같은 시계)를 준다. 컨텍스트를 소유한 스레드에서만 부른다.
        if ( _bInitialized == SW_FALSE || glGetInteger64v == nullptr )
            return false;
        GLint64 now{ 0 };
        glGetInteger64v( GL_TIMESTAMP, &now );
        if ( now <= 0 )
            return false;
        outGPUNanos = RHITimestampFrame::convertTickToNanos( static_cast<uint64>( now ), 1.0 );
        return true;
    }

    void OpenGLRHIDevice::writeTimestampSlot( uint32 slotIndex )
    {
        if ( isTimestampActive() == false || slotIndex >= constant::render::kMaxGPUTimestampSlot )
            return;

        // glQueryCounter 는 Begin/End 쌍이 아니다. 한 번 부르면 "여기까지 GPU 가 끝낸 시각" 이 찍힌다.
        glQueryCounter( _arrTimestampQuery[_frameFenceRing.getTimestampBase() + slotIndex], GL_TIMESTAMP );
        _timestampRing.markWritten( slotIndex );
    }

    void OpenGLRHIDevice::ensureTimestampQueries()
    {
        if ( _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE || _bTimestampReady.load( std::memory_order_relaxed ) != SW_FALSE )
            return;
        // GL 3.3 코어이지만 로더가 채우지 못했을 수 있다. 없으면 이 백엔드는 조용히 보고하지 않는다.
        const bool bQueryFunctionsMissing = glGenQueries == nullptr || glQueryCounter == nullptr || glGetQueryObjectui64v == nullptr ||
                                            glGetQueryObjectiv == nullptr;
        if ( bQueryFunctionsMissing )
            return;

        constexpr uint32 kQueryCount = constant::render::kMaxGPUTimestampSlot * constant::render::kMaxFrameCountInFlight;
        glGenQueries( static_cast<GLsizei>( kQueryCount ), _arrTimestampQuery );
        if ( _arrTimestampQuery[0] == 0 )
            return;
        _bTimestampReady.store( SW_TRUE, std::memory_order_release ); // 위에서 만든 쿼리를 다른 스레드가 본다
    }

    void OpenGLRHIDevice::collectTimestampsForSlot()
    {
        _timestampFrame._listMicro.clear();
        const uint32               ringSlot    = _frameFenceRing.getRecordingSlot();
        const GPUTimestampSlotMask writtenMask = _timestampRing.getSlotMask( ringSlot );
        if ( isTimestampActive() == false || writtenMask.any() == false )
            return;

        const uint32         base = _frameFenceRing.getTimestampBase();
        uint64               arrTick[constant::render::kMaxGPUTimestampSlot]{};
        GPUTimestampSlotMask readyMask{};
        for ( uint32 slotIndex = 0; slotIndex < constant::render::kMaxGPUTimestampSlot; ++slotIndex )
        {
            if ( writtenMask.test( slotIndex ) == false )
                continue;

            // 가용 여부부터 묻는다. 바로 결과를 읽으면 GL 이 그 자리에서 GPU 를 기다려,
            // 측정하려던 파이프라인을 멈춰 세운다. 그러면 측정값이 거짓이 된다.
            GLint bAvailable{ 0 };
            glGetQueryObjectiv( _arrTimestampQuery[base + slotIndex], GL_QUERY_RESULT_AVAILABLE, &bAvailable );
            if ( bAvailable == GL_FALSE )
                continue;

            GLuint64 tick{ 0 };
            glGetQueryObjectui64v( _arrTimestampQuery[base + slotIndex], GL_QUERY_RESULT, &tick );
            arrTick[slotIndex] = tick;
            readyMask.set( slotIndex );
        }
        // GL 타임스탬프는 나노초다.
        RHITimestampFrame::tryResolve( arrTick, readyMask, _timestampRing.getComputeQueueMask( ringSlot ), 1.0, _timestampFrame );
    }

    unique_ptr<IRHISwapChain> OpenGLRHIDevice::buildSwapChainInternal( const RHISwapChainDesc& desc )
    {
        void* const pSurface = _platformContext != nullptr ? _platformContext->createWindowSurface( desc ) : nullptr;
        if ( pSurface == nullptr )
            return nullptr;
        return make_unique<SwapChain>( pSurface, desc._extent );
    }

    IRHISwapChain* OpenGLRHIDevice::attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain )
    {
        return _windowSwapChains.add( std::move( pSwapChain ) );
    }

    void OpenGLRHIDevice::resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        static_cast<SwapChain&>( swapChain ).setRotation( RHISurfaceRotation{ RHISurfaceTransform::Identity, extent } ); // 이 디바이스가 만든 것만 들어온다(`createSwapChain`)
    }

    void OpenGLRHIDevice::destroySwapChainInternal( IRHISwapChain& swapChain )
    {
        SwapChain& window = static_cast<SwapChain&>( swapChain );
        // 걸린 표면을 걸린 채 놓지 않는다 — 놓기 전에 메인 창으로 옮긴다(종료 길 `shutdownInternal` 과 같은 순서). 문맥을 쥔 스레드만 건다(GLX 는 남의 문맥에 걸면 BadAccess).
        const bool bCurrentHere = _pCurrentSwapChain == &window && _contextOwnerThread.load( std::memory_order_acquire ) == ThreadUtil::getCurrentThreadID();
        if ( bCurrentHere )
            (void)bindSwapChain( _swapChain );
        if ( _platformContext != nullptr )
            _platformContext->destroyWindowSurface( window.getSurface() );
        if ( _pCurrentSwapChain == &window )
            _pCurrentSwapChain = nullptr; // 사라진 창이다 — 다음 걸기가 새로 건다(같은 주소에 새 창이 와도 걸린 것으로 보지 않는다)
        _windowSwapChains.remove( window );
    }

    OpenGLRHIDevice::SwapChain* OpenGLRHIDevice::useSwapChain( IRHISwapChain* pSwapChain )
    {
        SwapChain* const pTarget = pSwapChain != nullptr ? static_cast<SwapChain*>( pSwapChain ) : &_swapChain;
        if ( bindSwapChain( *pTarget ) == false )
            return nullptr;
        if ( pTarget != &_swapChain )
            (void)_windowSwapChains.markUsedThisFrame( *pTarget );
        return pTarget;
    }

    bool OpenGLRHIDevice::bindSwapChain( SwapChain& swapChain )
    {
        if ( &swapChain == _pCurrentSwapChain )
            return true;
        if ( _platformContext == nullptr || _platformContext->makeCurrentOnWindowSurface( swapChain.getSurface() ) == false )
            return false;
        _pCurrentSwapChain = &swapChain;
        return true;
    }

    void OpenGLRHIDevice::collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const
    {
        _bindless.collectOccupancy( outValue );
    }

    void OpenGLRHIDevice::beginFrameInternal()
    {
        if ( _bInitialized == SW_FALSE )
            return;

        if ( _platformContext != nullptr )
            _platformContext->rebindForFrame();
        _frameStreamContext->beginRecording(); // 프레임 스트림은 프레임마다 새 기록이다(다른 백엔드의 새 커맨드 버퍼와 같다)
        (void)bindSwapChain( _swapChain );     // 지난 프레임 끝에 메인 창으로 돌아오지 못했으면 다시 건다(`rebindForFrame` 은 WGL 만 건다)

        // 백버퍼(FBO 0) 바인딩과 클리어는 여기서 하지 않는다. beginFrame 은 프레임 수명주기(GL 은
        // 컨텍스트 확보)만 맡고, 백버퍼를 바인딩하고 클리어하는 것은 RenderThread 가 여는 명시적
        // beginRenderPass(`kRHIBackBufferTexture`) 뿐이다. 뷰포트만 창 크기 전체로 되돌려 둔다.
        glViewport( 0, 0, static_cast<GLsizei>( _swapChain.getImageExtent()._width ), static_cast<GLsizei>( _swapChain.getImageExtent()._height ) );

        // 이 슬롯은 곧 다시 쓴다. 덮어쓰기 전에 지난 바퀴의 결과를 한 번만 묻는다.
        ensureTimestampQueries();
        collectTimestampsForSlot();
        _timestampRing.beginFrame( _frameFenceRing.getRecordingSlot() );

        _programCache.saveIfDue(); // 실행 중에 죽어도 주기 앞까지의 컴파일이 남는다
    }

    void OpenGLRHIDevice::endFrameInternal( bool bVsync, bool bPresent )
    {
        if ( _bInitialized == SW_FALSE )
            return;

        // present 여부와 무관하게 이번 프레임의 슬롯은 다 기록됐다. 칸에 굳힌다(칸은 `retireFrameOnGPU` 의 제출 표시로 넘어간다).
        (void)_timestampRing.closeFrame( _frameFenceRing.getRecordingSlot() );

        // 이 프레임에 그린 다른 창을 먼저 내보내고 메인 창으로 돌아간다(아래 present 가 메인 창을 다시 건다).
        for ( SwapChain* pWindow : _windowSwapChains.getFrameList() )
        {
            if ( bPresent && bindSwapChain( *pWindow ) )
                _platformContext->presentWindowSurface( pWindow->getSurface() );
        }
        _windowSwapChains.clearFrame();
        (void)bindSwapChain( _swapChain ); // 실패는 다음 프레임 시작이 다시 건다

        if ( bPresent == false )
        {
            retireFrameOnGPU();
            return;
        }

        const int8 desired = bVsync ? 1 : 0;
        if ( _lastVsync != desired )
        {
            if ( _platformContext != nullptr )
                _platformContext->setSwapInterval( bVsync );
            _lastVsync = desired;
        }

        presentRotatedBackBuffer(); // 위에서 메인 창을 걸었다 — 기본 프레임버퍼는 메인 창의 것이다
        if ( _platformContext != nullptr )
            _platformContext->present();
        retireFrameOnGPU();
    }

    bool OpenGLRHIDevice::waitIdleInternal()
    {
        if ( _bInitialized == SW_FALSE )
            return false;

        bool bIdle = false;
        {
            const ScopedContext contextScope( this );
            if ( contextScope.isHeld() == false )
                return false; // 펜스를 못 달아 GPU 가 쉬는지 모른다. 낸 프레임 펜스도 그대로 둔다
            // glFinish 는 시한을 받지 않는다. 펜스는 앞선 모든 명령 뒤에 신호하므로 그 펜스를 공통 GPU 대기로 기다리면 같은 지점이다.
            void* pIdleSync = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
            if ( pIdleSync == nullptr )
                reportDeviceLost( "waitIdle: glFenceSync returned no fence" );
            else
                bIdle = waitForSync( pIdleSync, "waitIdle: glClientWaitSync" );
            glDeleteSync( static_cast<GLsync>( pIdleSync ) ); // 0 은 GL 이 무시한다
            // GPU 가 쉰다(잃었으면 더 기다릴 것이 없다). 낸 프레임 펜스를 놓는다.
            for ( void*& rpSync : _arrFrameDoneSync )
            {
                if ( rpSync != nullptr )
                    glDeleteSync( static_cast<GLsync>( rpSync ) );
                rpSync = nullptr;
            }
            _frameFenceRing.markAllCompleted();
            // 낸 전송도 모두 끝났다. 펜스를 놓고 워터마크를 올린다.
            _transferQueue.retireAll( []( void*& pSync )
            {
                glDeleteSync( static_cast<GLsync>( pSync ) ); // 펜스 없는 항목(glFenceSync 실패)은 0 이라 GL 이 무시한다
                pSync = nullptr;
            } );
        }
        return bIdle && isDeviceLost() == false; // 잃었으면 끝났는지 모른다
    }

    bool OpenGLRHIDevice::waitForSync( void* pSync, const utf8* pWhat )
    {
        // https://registry.khronos.org/OpenGL-Refpages/gl4/html/glClientWaitSync.xhtml (ALREADY_SIGNALED · CONDITION_SATISFIED · TIMEOUT_EXPIRED · WAIT_FAILED)
        return waitForGPU( pWhat, [pSync]( Duration slice )
        {
            const GLenum waitResult = glClientWaitSync( static_cast<GLsync>( pSync ), GL_SYNC_FLUSH_COMMANDS_BIT, static_cast<GLuint64>( slice.toNanoseconds() ) );
            if ( waitResult == GL_TIMEOUT_EXPIRED )
                return RHIFenceWaitStep::Pending;
            return waitResult == GL_WAIT_FAILED ? RHIFenceWaitStep::DeviceLost : RHIFenceWaitStep::Reached;
        } );
    }

    uint64 OpenGLRHIDevice::endTransfer()
    {
        // 펜스는 앞선 모든 명령의 끝을 알린다. glFlush 로 명령을 GPU 로 내보내야 프레임을 돌리지 않아도 신호가 선다.
        void* pSync = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
        glFlush();
        // 펜스가 없으면 이 전송이 끝났는지 알 길이 없다 — 끝난 것으로 치지 않고 장치 손실로 둔다(티켓은 Failed, 이후 제출은 Rejected).
        if ( pSync == nullptr )
            reportDeviceLost( "endTransfer: glFenceSync returned no fence" );
        const uint64 serial = _transferQueue.enqueue( pSync );
        retireFinishedTransfers(); // 앞서 낸 전송 가운데 끝난 것을 모은다(이 스레드가 컨텍스트를 쥐고 있다)
        return serial;
    }

    void OpenGLRHIDevice::retireFinishedTransfers()
    {
        // 큐의 펜스는 모두 endTransfer 가 단 것이다. 펜스가 없는 항목(glFenceSync 실패)은 glClientWaitSync 가 GL_WAIT_FAILED 로 돌려 손실로 남는다.
        _transferQueue.retireDone(
            [this]( void*& pSync )
        {
            const GLenum waitResult = glClientWaitSync( static_cast<GLsync>( pSync ), 0, 0 );
            if ( waitResult == GL_WAIT_FAILED )
            {
                // 실패한 항목은 큐 맨 앞에 남아 매 프레임 다시 여기로 온다 — 처음 표시한 때만 로그를 남긴다.
                reportDeviceLost( "pollTransfer: glClientWaitSync failed on a transfer fence" );
                return false;
            }
            return waitResult != GL_TIMEOUT_EXPIRED;
        },
            []( void*& pSync )
        {
            glDeleteSync( static_cast<GLsync>( pSync ) ); // 끝났다고 본 펜스만 온다 — 펜스가 없는 항목은 위에서 끝나지 않는다
            pSync = nullptr;
        } );
        // 할당기가 단독 구간을 돌려받았으면 그 일회성 버퍼를 지운다. 버퍼는 컨텍스트가 있어야 지우므로 컨텍스트를 쥔 이곳(프레임 끝 · 제출 · 폴링)에서만 한다.
        const uint64 watermark = _transferSerials.getWatermark();
        deleteIdleDedicatedBuffer( _stagingRing, watermark );
        deleteIdleDedicatedBuffer( _readbackRing, watermark );
    }

    void OpenGLRHIDevice::deleteIdleDedicatedBuffer( OpenGLTransferRing& ring, uint64 completedSerial )
    {
        if ( ring._dedicated._buffer == 0 )
            return;
        ring._allocator.freeCompleted( completedSerial );
        if ( ring._allocator.hasLiveDedicated() )
            return;
        deleteDedicatedBuffer( ring._dedicated );
    }

    void OpenGLRHIDevice::deleteDedicatedBuffer( OpenGLDedicatedTransferBuffer& rDedicated )
    {
        if ( rDedicated._buffer == 0 )
            return;
        GLuint name = rDedicated._buffer;
        glDeleteBuffers( 1, &name ); // 매핑된 버퍼를 지우면 매핑도 풀린다
        getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( &rDedicated ) );
        rDedicated = OpenGLDedicatedTransferBuffer{};
    }

    RHISubmitResult OpenGLRHIDevice::attachDedicatedBuffer( OpenGLTransferRing& ring, RHIStagingSpan& span, const utf8* pCaller )
    {
        // 버퍼를 만드는 동안만 컨텍스트를 빌린다. 바이트 복사(업로드)는 돌아간 뒤 컨텍스트 밖에서 한다.
        const ScopedContext contextScope( this );
        const uint64        sizeBytes = span.getSizeBytes();
        if ( contextScope.isHeld() == false )
        {
            ring._allocator.free( std::move( span ) );
            SW_LOG_ERROR_ID( "OpenGL.GLContextCouldNot", "%#: the GL context could not be acquired to create a %#-byte single transfer buffer; submit again later", pCaller, sizeBytes );
            return RHISubmitResult::Busy;
        }
        OpenGLDedicatedTransferBuffer& rDedicated = ring._dedicated;
        deleteDedicatedBuffer( rDedicated ); // 할당기가 이미 돌려받았지만 아직 지우지 못한 앞 단독 버퍼
        rDedicated._pMapped = createPersistentRingBuffer( sizeBytes, ring._mapFlags, rDedicated._buffer );
        if ( rDedicated._pMapped == nullptr )
        {
            ring._allocator.free( std::move( span ) );
            SW_LOG_ERROR_ID( "OpenGL.ByteSingleTransferBuffer", "%#: a %#-byte single transfer buffer could not be created or mapped; the transfer is rejected", pCaller, sizeBytes );
            return RHISubmitResult::Rejected;
        }
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( &rDedicated ), RHIMemoryType::Staging, sizeBytes );
        return RHISubmitResult::Accepted;
    }

    bool OpenGLRHIDevice::tryRetireFinishedTransfers()
    {
        if ( isGraphicsContextCurrent() )
        {
            retireFinishedTransfers();
            return true;
        }
        const bool bBorrowed = tryMakeCurrentAndRecordOwner() == ContextAcquireResult::Acquired;
        if ( bBorrowed == false )
            return false;
        retireFinishedTransfers();
        unbindGraphicsContext();
        return true;
    }

    RHISubmitResult OpenGLRHIDevice::allocateStagingSpan( OpenGLTransferRing& ring, uint64 sizeBytes, const utf8* pCaller, RHIStagingSpan& outSpan )
    {
        if ( ring._buffer == 0 )
        {
            SW_LOG_ERROR_ID( "OpenGL.GLTransferRingUnavailable", "%#: the GL transfer ring is unavailable (needs OpenGL 4.4 / ARB_buffer_storage); the transfer is rejected", pCaller );
            return RHISubmitResult::Rejected;
        }
        // 차 있으면 펜스를 한 번 모아 본다(되읽기는 버린 읽기의 구간만 워터마크로 돌아온다. 가져갈 되읽기의 구간은 take 가 free 로 놓는다). 컨텍스트를 못 빌리면 모으지 못해 다시 보지 않는다.
        // 결과 옮기기 · 못 받은 구간 놓기 · 이유 로그는 세 백엔드가 같이 쓰는 한 곳이다 — 장치를 잃었으면(펜스 확인이 GL_WAIT_FAILED) 링이 다시 비지 않으므로 Full 도 Rejected 다(계약 2).
        // Busy 는 앞선 전송이 끝나거나 앞선 되읽기를 가져가면 비므로 호출자가 다시 제출한다.
        const RHISubmitResult submitResult = RHIStagingAllocator::allocateAndComplete( ring._allocator, _transferSerials, sizeBytes, "GL", pCaller, [this]
        { return tryRetireFinishedTransfers(); }, outSpan );
        if ( submitResult != RHISubmitResult::Accepted || outSpan.isDedicated() == false )
            return submitResult;
        return attachDedicatedBuffer( ring, outSpan, pCaller );
    }

    void OpenGLRHIDevice::retireFrameOnGPU()
    {
        const ScopedContext contextScope( this );
        if ( contextScope.isHeld() == false )
        {
            // 펜스를 달 수 없으면 이 프레임이 끝났는지 알 길이 없다. 끝난 것으로 치지 않고 장치 손실로 둔다(endTransfer 의 펜스 없음과 같다).
            reportDeviceLost( "endFrame: the GL context could not be acquired to fence the frame" );
            return;
        }
        // 링이 한 바퀴 돌았다. 이 칸은 kMaxFrameCountInFlight 프레임 앞의 것이니, 그 프레임이 끝나야 칸을 다시 쓴다.
        (void)_frameFenceRing.waitForRecordingSlot( [this]( uint32 slot, uint64 /*busySerial*/ )
        {
            void*& rpSlotSync = _arrFrameDoneSync[slot];
            (void)waitForSync( rpSlotSync, "endFrame: frame ring slot" );
            glDeleteSync( static_cast<GLsync>( rpSlotSync ) );
            rpSlotSync = nullptr;
            return true; // 실패는 장치 손실로 넘어갔다. 펜스는 새로 달아 칸은 다시 쓴다
        } );
        _arrFrameDoneSync[_frameFenceRing.getRecordingSlot()] = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
        (void)_frameFenceRing.markSubmitted();

        // 이미 끝난 프레임을 오래된 순서로 모은다(기다리지 않고 묻기만 한다).
        (void)_frameFenceRing.retire( [this]( uint32 slot, uint64 /*serial*/ )
        {
            void*&       rpSync     = _arrFrameDoneSync[slot];
            const GLenum pollResult = glClientWaitSync( static_cast<GLsync>( rpSync ), 0, 0 );
            if ( pollResult == GL_TIMEOUT_EXPIRED )
                return false;
            glDeleteSync( static_cast<GLsync>( rpSync ) );
            rpSync = nullptr;
            return true;
        } );
        // 프레임을 돌리는 스레드는 컨텍스트를 쥐고 있으니 여기서 전송 워터마크도 올린다(컨텍스트 없는 스레드의 폴링은 이 값을 본다).
        retireFinishedTransfers();
        releaseCompletedFrames();
    }

    unique_ptr<IRHICommandList> OpenGLRHIDevice::createCommandList()
    {
        return make_unique<OpenGLRHICommandContext>( this, true );
    }

    void OpenGLRHIDevice::executeCommandListInternal( IRHICommandList* /*pCmdList*/ )
    {
        // 기록이 이미 GL 호출로 즉시 나갔으므로(beginCommandList 에서 컨텍스트 재바인딩까지 마침)
        // 순서를 맞출 일은 없다. 다만 GL 도 커맨드를 모아 뒀다가 보내므로, 즉시 모드에서는
        // 리스트 경계마다 밀어내 오류가 어느 리스트에서 났는지 드러나게 한다.
        if ( _bImmediateSubmit )
            glFlush();
    }
} // namespace sw
