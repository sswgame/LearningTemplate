#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Diagnostics/ScopedProgressReport.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/GL/OpenGLRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/RHICheckedTextureUpload.h"
#include "Engine/Rendering/Graphics/RHI/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITextureTransferUtil.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include <glad/gl.h>

namespace sw
{
    namespace
    {
        // S3TC 는 확장이라 glad 헤더에 없다. 값은 EXT_texture_compression_s3tc 그대로다.
        constexpr GLenum kGlCompressedRGBAS3tcDxt1 = 0x83F1;
        constexpr GLenum kGlCompressedRGBAS3tcDxt3 = 0x83F2;
        constexpr GLenum kGlCompressedRGBAS3tcDxt5 = 0x83F3;
        constexpr GLenum kGlCompressedRgRgtc2      = 0x8DBD;
        // S3TC 의 sRGB 짝입니다(EXT_texture_sRGB · ES 는 EXT_texture_compression_s3tc_srgb, 값은 두 확장이 같다).
        constexpr GLenum kGlCompressedSRGBAlphaS3tcDxt1 = 0x8C4D;
        constexpr GLenum kGlCompressedSRGBAlphaS3tcDxt3 = 0x8C4E;
        constexpr GLenum kGlCompressedSRGBAlphaS3tcDxt5 = 0x8C4F;

        /**
         * @brief RHIFormat 하나의 GL 세 값(internalFormat · (pixel) format · type)입니다.
         * @details 세 값을 한 줄에 두어 포맷을 더할 때 한 자리만 고치게 합니다. 압축 포맷은 internal 만 있습니다(glCompressedTexImage
         *          경로라 format · type 은 쓰지 않습니다). `Unknown`(첨부 없음)은 셋 다 0 입니다.
         */
        struct OpenGLFormatRow
        {
            GLenum _internalFormat;
            GLenum _pixelFormat;
            GLenum _pixelType;
        };

        constexpr auto kArrFormatRow = EnumArray<RHIFormat, OpenGLFormatRow>::makeKeyed( {
            {       RHIFormat::R8G8B8A8_UNORM,                         { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE }},
            {       RHIFormat::B8G8R8A8_UNORM,                         { GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE }},
            // half 는 GL_HALF_FLOAT 다. GL_FLOAT 로 두면 GL 이 픽셀당 16 바이트를 읽고 쓰는데 엔진이 잡아 둔 버퍼는
            // 8 바이트/픽셀이다(`RHIFormatInfo::getBlockInfo` 가 기준). HDR 첨부를 CPU 로 되읽는 경로(스크린샷 · 렌더 타깃 패널)가
            // 버퍼를 두 배로 넘겨 써서 그냥 죽는다.
            {   RHIFormat::R16G16B16A16_FLOAT,                          { GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT }},
            {    RHIFormat::D24_UNORM_S8_UINT, { GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8 }},
            {      RHIFormat::R32G32B32_FLOAT,                                 { GL_RGB32F, GL_RGB, GL_FLOAT }},
            {         RHIFormat::R32G32_FLOAT,                                   { GL_RG32F, GL_RG, GL_FLOAT }},
            {            RHIFormat::R32_FLOAT,                                   { GL_R32F, GL_RED, GL_FLOAT }},
            {              RHIFormat::Unknown,                                                     { 0, 0, 0 }},
            {            RHIFormat::BC1_UNORM,                             { kGlCompressedRGBAS3tcDxt1, 0, 0 }},
            {            RHIFormat::BC2_UNORM,                             { kGlCompressedRGBAS3tcDxt3, 0, 0 }},
            {            RHIFormat::BC3_UNORM,                             { kGlCompressedRGBAS3tcDxt5, 0, 0 }},
            {            RHIFormat::BC4_UNORM,                               { GL_COMPRESSED_RED_RGTC1, 0, 0 }},
            {            RHIFormat::BC5_UNORM,                                  { kGlCompressedRgRgtc2, 0, 0 }},
            {            RHIFormat::BC7_UNORM,                         { GL_COMPRESSED_RGBA_BPTC_UNORM, 0, 0 }},
            {            RHIFormat::BC6H_UF16,                 { GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT, 0, 0 }},
            {             RHIFormat::R8_UNORM,                             { GL_R8, GL_RED, GL_UNSIGNED_BYTE }},
            {         RHIFormat::R16G16_SNORM,                              { GL_RG16_SNORM, GL_RG, GL_SHORT }},
            {       RHIFormat::ASTC_4x4_UNORM,         { OpenGLRHIDeviceFormat::kCompressedRGBAASTC4x4, 0, 0 }},
            {     RHIFormat::ETC2_RGBA8_UNORM,        { OpenGLRHIDeviceFormat::kCompressedRGBA8ETC2EAC, 0, 0 }},
            {        RHIFormat::EAC_R11_UNORM,              { OpenGLRHIDeviceFormat::kCompressedR11EAC, 0, 0 }},
            {       RHIFormat::EAC_RG11_UNORM,             { OpenGLRHIDeviceFormat::kCompressedRG11EAC, 0, 0 }},
            {   RHIFormat::R32G32B32A32_FLOAT,                               { GL_RGBA32F, GL_RGBA, GL_FLOAT }},
            {         RHIFormat::R16G16_FLOAT,                              { GL_RG16F, GL_RG, GL_HALF_FLOAT }},
            {    RHIFormat::R10G10B10A2_UNORM,        { GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV }},
            // sRGB 짝: GL_SRGB8_ALPHA8 은 GL 2.1 · ES 3.0 코어, BPTC sRGB 는 GL 4.2 코어, ASTC · ETC2 sRGB 는 선형 짝과 같은 확장 · 판에 든다.
            {  RHIFormat::R8G8B8A8_UNORM_SRGB,                  { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE }},
            {  RHIFormat::B8G8R8A8_UNORM_SRGB,                  { GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE }},
            {       RHIFormat::BC1_UNORM_SRGB,                        { kGlCompressedSRGBAlphaS3tcDxt1, 0, 0 }},
            {       RHIFormat::BC2_UNORM_SRGB,                        { kGlCompressedSRGBAlphaS3tcDxt3, 0, 0 }},
            {       RHIFormat::BC3_UNORM_SRGB,                        { kGlCompressedSRGBAlphaS3tcDxt5, 0, 0 }},
            {       RHIFormat::BC7_UNORM_SRGB,                   { GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM, 0, 0 }},
            {  RHIFormat::ASTC_4x4_UNORM_SRGB,  { OpenGLRHIDeviceFormat::kCompressedSRGB8Alpha8ASTC4x4, 0, 0 }},
            {RHIFormat::ETC2_RGBA8_UNORM_SRGB,  { OpenGLRHIDeviceFormat::kCompressedSRGB8Alpha8ETC2EAC, 0, 0 }},
        } );
        static_assert( RHIFormatInfo::isEverySRGBRowDistinct( kArrFormatRow, &OpenGLFormatRow::_internalFormat, GLenum{ 0 } ), "kArrFormatRow: an sRGB row reuses its linear GL internal format" );

        /** @brief 표에 없는 포맷(범위 밖)은 셋 다 0 인 `Unknown` 행입니다. */
        const OpenGLFormatRow& getFormatRow( RHIFormat format )
        {
            return format < RHIFormat::Count ? kArrFormatRow[format] : kArrFormatRow[RHIFormat::Unknown];
        }

        /// @brief `GL_UNPACK_ALIGNMENT` · `GL_PACK_ALIGNMENT` 의 GL 기본값입니다. 가드 밖에서는 늘 이 값이다.
        constexpr GLint kGlDefaultPixelStoreAlignment = 4;

        /**
         * @class ScopedStagingPixelStore
         * @brief 링을 @p kBufferTarget 에 걸고 행 정렬(@p kAlignmentName)을 1 로 두는 동안의 가드이고, 소멸자에서 GL 기본값(0, 4)으로 되돌립니다. 언팩 · 팩 두 별칭으로 쓴다.
         * @details 가드 밖의 상태는 늘 기본값이다. 주의: PBO 가 걸린 채 클라이언트 포인터로 올리거나 읽는 호출(초기화의 1x1 흰 텍스처, ImGui 백엔드의 폰트 텍스처, `glReadPixels`)이
         *          나가면 GL 이 그 포인터를 PBO 오프셋으로 받아 엉뚱한 바이트를 올리거나 링의 엉뚱한 자리에 쓴다. 손으로 되돌리면 중간의 이른 반환 하나가 상태를 샌다.
         *          행 정렬 1 은 행이 빈틈없이 이어진 데이터(R32G32B32 의 12 바이트 행, R8 의 홀수 폭 행, `RHITextureMipSpan::_rowBytes`) 때문이다.
         */
        template <GLenum kBufferTarget, GLenum kAlignmentName>
        class ScopedStagingPixelStore
        {
        public:
            explicit ScopedStagingPixelStore( GLuint ringBuffer )
            {
                glBindBuffer( kBufferTarget, ringBuffer );
                glPixelStorei( kAlignmentName, 1 );
            }
            ~ScopedStagingPixelStore()
            {
                glPixelStorei( kAlignmentName, kGlDefaultPixelStoreAlignment );
                glBindBuffer( kBufferTarget, 0 );
            }
            ScopedStagingPixelStore( const ScopedStagingPixelStore& )            = delete;
            ScopedStagingPixelStore& operator=( const ScopedStagingPixelStore& ) = delete;
        };

        /** @brief 스테이징 링에서 텍스처로 올리는 동안의 언팩 상태(`GL_PIXEL_UNPACK_BUFFER` = 링)입니다. */
        using ScopedStagingUnpack = ScopedStagingPixelStore<GL_PIXEL_UNPACK_BUFFER, GL_UNPACK_ALIGNMENT>;
        /** @brief 되읽기 링으로 읽는 동안의 팩 상태(`GL_PIXEL_PACK_BUFFER` = 되읽기 링)입니다. */
        using ScopedStagingPack = ScopedStagingPixelStore<GL_PIXEL_PACK_BUFFER, GL_PACK_ALIGNMENT>;

        /**
         * @brief @p stageDesc 의 SPIR-V 를 @p stage 셰이더로 올리고 진입점으로 특수화합니다(GL_ARB_gl_spirv). 부르는 쪽이 glShaderBinary 가 있는지 먼저 본다.
         * @return 특수화한 셰이더 이름입니다. 실패하면 @p pStageName · @p label 과 정보 로그를 `OpenGLRHIDevice.ShaderSpecializeFailed` 로 남기고 셰이더를 지운 뒤 0 입니다.
         */
        GLuint compileSPIRVShader( GLenum stage, const RHICompiledShaderStage& stageDesc, const utf8* pStageName, string_view label )
        {
            const GLuint shader = glCreateShader( stage );
            glShaderBinary( 1, &shader, GL_SHADER_BINARY_FORMAT_SPIR_V, stageDesc._bytecode.data(), static_cast<GLsizei>( stageDesc._bytecode.size() ) );
            glSpecializeShader( shader, stageDesc._entryPoint.c_str(), 0, nullptr, nullptr );
            GLint compiled = GL_FALSE;
            glGetShaderiv( shader, GL_COMPILE_STATUS, &compiled );
            if ( compiled == GL_TRUE )
                return shader;
            GLchar arrInfoLog[constant::buffer::kMax1024];
            glGetShaderInfoLog( shader, sizeof( arrInfoLog ), nullptr, arrInfoLog );
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.ShaderSpecializeFailed", "%# 셰이더 특수화 실패(%#): %#", pStageName, label, arrInfoLog );
            glDeleteShader( shader );
            return 0;
        }

        /** @brief SPIR-V 셰이더를 올릴 수 있는지(GL_ARB_gl_spirv)입니다. 없으면 `OpenGLRHIDevice.GLARBGlSPIRV` 를 남기고 false 입니다. */
        [[nodiscard]] bool hasGlSPIRV()
        {
            if ( glad_glShaderBinary != nullptr && glad_glSpecializeShader != nullptr )
                return true;
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.GLARBGlSPIRV", "GL_ARB_gl_spirv unavailable (glShaderBinary/glSpecializeShader null)" );
            return false;
        }

        /** @brief 텍스처 GL 이름과 복사용 FBO 이름을 지웁니다. 0 인 이름은 건너뜁니다. 해제 큐에서 GL 컨텍스트가 있는 쪽에서 부릅니다. */
        void deleteTextureNames( GLuint fboName, GLuint textureName )
        {
            if ( fboName != 0 )
            {
                GLuint name = fboName;
                glDeleteFramebuffers( 1, &name );
            }
            if ( textureName != 0 )
            {
                GLuint name = textureName;
                glDeleteTextures( 1, &name );
            }
        }
    } // namespace

    uint32 OpenGLRHIDevice::getGlTextureName( RHITextureHandle texture ) const
    {
        if ( texture == nullptr )
            return 0;
        const OpenGLTextureRecord* pRecord = resolveTexture( texture );
        return pRecord != nullptr ? pRecord->_texture : 0;
    }

    bool OpenGLRHIDevice::supportsTextureFormat( RHIFormat format ) const
    {
        const RHIFormat linear = RHIFormatInfo::toLinear( format ); // sRGB 짝은 선형 짝과 같은 확장(KHR_texture_compression_astc_ldr) · 판(GL 4.3 ETC2)에 든다
        if ( linear == RHIFormat::ASTC_4x4_UNORM )
            return _bTextureASTC != SW_FALSE;
        const bool bETC2Family = linear == RHIFormat::ETC2_RGBA8_UNORM || linear == RHIFormat::EAC_R11_UNORM || linear == RHIFormat::EAC_RG11_UNORM;
        if ( bETC2Family )
            return _bTextureETC2 != SW_FALSE;
        return getFormatRow( format )._internalFormat != 0;
    }

    RHIBufferHandle OpenGLRHIDevice::createBufferNative( const RHIBufferDesc& desc )
    {
        // 머티리얼 상수 버퍼는 게임 스레드(Material::initialize)에서 만든다. 컨텍스트가 없으면 핸들만 받고 생성은 렌더 스레드로 미룬다(`createGlBuffer`).
        OpenGLRHIDevice::OpenGLBufferCreateDesc createDesc{};
        vector<uint8>                           listZero; // GPUVertex 의 0 내용(생성이 끝날 때까지 산다)
        switch ( desc._kind )
        {
            case RHIBufferKind::Constant:
            case RHIBufferKind::ConstantPage: // UBO 하나를 구간이 나눠 쓴다(감사 R-4). 프레임 칸 복제는 드라이버의 이름 바꾸기가 맡는다.
            {
                createDesc._sizeBytes = MathUtil::align( desc._sizeBytes, constant::render::kConstantBufferAlignment );
                createDesc._usage     = GL_DYNAMIC_DRAW;
                break;
            }
            case RHIBufferKind::Structured:
            {
                // SSBO 다. 같은 이름을 GL_DRAW_INDIRECT_BUFFER · GL_DISPATCH_INDIRECT_BUFFER 로도 건다(버퍼 객체는 대상을 가리지 않는다).
                // 할당은 정렬 크기, 첫 내용은 실제 크기다(`createGlBufferName` 이 둘을 나눠 올린다).
                createDesc._sizeBytes = MathUtil::align( desc._sizeBytes, constant::render::kConstantBufferAlignment );
                createDesc._usage     = GL_DYNAMIC_DRAW;
                createDesc._pData     = desc._pInitialData;
                createDesc._dataBytes = desc._pInitialData != nullptr ? desc._sizeBytes : 0;
                break;
            }
            case RHIBufferKind::GPUVertex:
            {
                // GL 버퍼는 어느 것이든 glCopyBufferSubData 의 도착이 된다. 0 으로 채운 정점 버퍼와 같다.
                listZero.assign( desc._sizeBytes, uint8{ 0 } );
                createDesc._sizeBytes = desc._sizeBytes;
                createDesc._usage     = GL_STATIC_DRAW;
                createDesc._pData     = listZero.data();
                createDesc._dataBytes = desc._sizeBytes;
                break;
            }
            case RHIBufferKind::Vertex:
            case RHIBufferKind::Index:
            {
                createDesc._sizeBytes = desc._sizeBytes;
                createDesc._usage     = GL_STATIC_DRAW;
                createDesc._pData     = desc._pInitialData;
                createDesc._dataBytes = desc._pInitialData != nullptr ? desc._sizeBytes : 0;
                break;
            }
            case RHIBufferKind::Readback:
            {
                // GL_STREAM_READ: GPU 가 쓰고 CPU 가 읽는 용도 힌트.
                createDesc._sizeBytes = desc._sizeBytes;
                createDesc._usage     = GL_STREAM_READ;
                break;
            }
        }
        return createDesc._usage != 0 ? createGlBuffer( createDesc ) : RHIBufferHandle{ 0 }; // 모르는 종류는 용도가 비어 있다(입구가 이미 거절했다)
    }

    uint64 OpenGLRHIDevice::findBufferAccessBytesNative( RHIBufferHandle buffer ) const
    {
        // 상수 버퍼도 칸이 하나다(프레임 칸 복제는 드라이버의 이름 바꾸기가 맡는다).
        return resolveGlBufferSize( buffer );
    }

    void OpenGLRHIDevice::writeConstantBufferSliceNative( const RHICheckedBufferWrite& write )
    {
        // 가드가 먼저다. 이름은 컨텍스트를 쥔 뒤에 푼다(미룬 생성이 그때 끝난다).
        const ScopedOpenGLContext contextScope( this );
        const GLuint              ubo = contextScope.isHeld() ? resolveGlBuffer( write.getBuffer() ) : 0;
        if ( ubo == 0 )
            return;
        // DSA(GL 4.5)라 바인딩을 건드리지 않는다. 이 파일의 텍스처 업로드(`glTextureSubImage3D`)와 같은 전제다.
        glNamedBufferSubData( ubo, static_cast<GLintptr>( write.getOffset() ), static_cast<GLsizeiptr>( write.getSize() ), write.getData() );
    }

    RHISubmitResult OpenGLRHIDevice::updateBufferRegionsNative( const RHICheckedBufferRegions& regions )
    {
        if ( _bInitialized == SW_FALSE )
            return RHISubmitResult::Rejected;
        const ScopedOpenGLContext contextScope( this ); // 이름보다 먼저 쥔다(미룬 생성이 이 갱신보다 앞서 끝난다)
        if ( contextScope.isHeld() == false )
            return RHISubmitResult::Busy; // 시한 안에 못 잡았다. 아무것도 쓰지 않았고 다음 프레임에 다시 낸다
        const GLuint name = resolveGlBuffer( regions.getBuffer() );
        if ( name == 0 )
            return RHISubmitResult::Rejected;

        // GL 은 제출 · 배리어가 없어 조각마다 부르는 비용이 거의 없다. glNamedBufferSubData(DSA, GL 4.5)는 바인딩 없이 쓰고 드라이버가 앞 드로우와 순서를 맞춘다.
        for ( uint32 regionIndex = 0; regionIndex < regions.getRegionCount(); ++regionIndex )
        {
            const RHIBufferCopyRegion& region = regions.getRegion( regionIndex );
            if ( region._sizeBytes == 0 )
                continue;
            glNamedBufferSubData( name, static_cast<GLintptr>( region._destinationOffset ), static_cast<GLsizeiptr>( region._sizeBytes ), regions.getRegionSource( regionIndex ) );
        }
        return RHISubmitResult::Accepted;
    }

    bool OpenGLRHIDevice::destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased )
    {
        if ( buffer == nullptr )
            return false;

        ScopedOpenGLContext contextScope( this );

        OpenGLRHIDevice::OpenGLBufferRecord taken{};
        if ( _gpuBuffers.take( buffer, taken ) == false )
            return false;
        const uint32 glName = taken._glName;

        _bindless.releaseOwnedBy( buffer );

        OpenGLRHIDevice* pDevice   = this;
        auto             releaseCb = [glBuffer = glName, pDevice]()
        {
            GLuint name = glBuffer;
            glDeleteBuffers( 1, &name );
            pDevice->_meshVaoAttribShadow.invalidateBuffer( glBuffer ); // 이름이 새 버퍼에 다시 나오면 사본이 같아 보여 지운 버퍼로 그린다
        };
        outReleased._release = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, releaseCb );
        return true;
    }

    bool OpenGLRHIDevice::readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination )
    {
        if ( _bInitialized == SW_FALSE )
            return false;
        const ScopedOpenGLContext contextScope( this );
        const GLuint              name = contextScope.isHeld() ? resolveGlBuffer( readback ) : 0;
        if ( name == 0 )
            return false;
        // 종류(GL_STREAM_READ 로 만든 읽기 버퍼) · 크기는 입구가 봤다(`IRHIDevice::readReadbackBuffer`).
        glGetNamedBufferSubData( name, 0, static_cast<GLsizeiptr>( sizeBytes ), pDestination );
        return true;
    }

    // 길이를 나누지 않는다: 검사 · 링 복사 · 컨텍스트 빌려 올리기 · 펜스의 순서가 곧 뜻이다(전송 계약 1 · 2 · 4).
    bool OpenGLRHIDevice::pollTextureTransferReadyNative()
    {
        // 잃은 뒤에는 워터마크가 멈춰 링이 비지 않으므로, 받아 주면 할당이 Busy 로 끝없이 되풀이된다.
        return _bInitialized != SW_FALSE && _transferSerials.isLost() == false;
    }

    RHITransferSubmit OpenGLRHIDevice::submitTextureUploadNative( const RHICheckedTextureUpload& upload )
    {
        const RHITextureHandle                texture = upload.getTexture();
        OpenGLRHIDevice::OpenGLTextureRecord* pRecord = resolveTexture( texture );
        if ( pRecord == nullptr || pRecord->_texture == 0 ) // 공용 입구가 서술로 이미 봤다. 그 사이 놓인 핸들만 여기 온다
            return RHITransferSubmit::makeRejected();
        // 형식(깊이 거절) · 면 · 밉 · 바이트는 공용 입구가 봤다(RHICheckedTextureUpload).
        const uint32 mipCount   = upload.getMipCount();
        const uint32 arraySlice = upload.getArraySlice();

        // 밉은 원본 안에 빈틈없이 이어져 있다(RHICheckedTextureUpload) — 링에는 마지막 밉의 끝까지 한 번에 복사하고, 밉마다 링 오프셋으로 올린다.
        // 링보다 큰 업로드는 링이 빌 때 혼자 일회성 버퍼(단독 구간)로 들어가고, 단독 상한까지 넘으면 Rejected 다(allocateStagingSpan 이 이유와 설정 이름을 로그로 남긴다).
        // 나눠 올리는 경로는 두지 않는다 — 앞 조각의 GPU 완료를 제출 안에서 기다려야 한다.
        const RHITextureMipSpan& lastMip     = upload.getMip( mipCount - 1 );
        const uint64             stagedBytes = static_cast<uint64>( lastMip._offsetBytes ) + lastMip._sizeBytes;
        RHIStagingSpan           staging{};
        const RHISubmitResult    allocation = allocateStagingSpan( _stagingRing, stagedBytes, "submitTextureUpload", staging );
        if ( allocation != RHISubmitResult::Accepted )
            return RHITransferSubmit::fromUnaccepted( allocation );
        // 복사는 컨텍스트 밖에서 한다(계약 1: 반환 전에 소스를 복사한다). 컨텍스트를 빌리는 시간은 PBO 바인딩, 텍스처 명령, 펜스뿐이다.
        Memory::copy( _stagingRing.getBytes( staging ), upload.getMip( 0 )._pData, static_cast<size_t>( stagedBytes ) );

        // 컨텍스트를 빌려 올린다(어느 스레드에서나 제출할 수 있다 — 계약 4). 렌더 스레드가 프레임 끝까지 쥐고 있으면 기다리다 못 얻을 수 있고, 그때는 나중에 다시 시도하면 된다.
        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
        {
            _stagingRing._allocator.free( std::move( staging ) );
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.SubmitTextureUploadGLContextCould", "submitTextureUpload: the GL context could not be acquired; submit again later" );
            return RHITransferSubmit::makeBusy();
        }
        const bool             bCompressed = RHIFormatInfo::isBlockCompressed( pRecord->_format );
        const OpenGLFormatRow& formatRow   = getFormatRow( pRecord->_format );
        const GLenum           glInternal  = formatRow._internalFormat;
        const GLenum           glFormat    = formatRow._pixelFormat;
        const GLenum           glType      = formatRow._pixelType;
        {
            const ScopedStagingUnpack unpack( _stagingRing.getBuffer( staging ) );
            if ( pRecord->_target == GL_TEXTURE_2D )
            {
                glBindTexture( GL_TEXTURE_2D, pRecord->_texture );
                for ( uint32 mip = 0; mip < mipCount; ++mip )
                {
                    const RHITextureMipSpan& span    = upload.getMip( mip );
                    const void*              pPixels = toGlBufferOffset( staging.getOffsetBytes() + span._offsetBytes );
                    if ( bCompressed )
                    {
                        glCompressedTexSubImage2D( GL_TEXTURE_2D, static_cast<GLint>( span._mip ), 0, 0, static_cast<GLsizei>( span._width ),
                                                   static_cast<GLsizei>( span._height ), glInternal, static_cast<GLsizei>( span._sizeBytes ), pPixels );
                    }
                    else
                    {
                        glTexSubImage2D( GL_TEXTURE_2D, static_cast<GLint>( span._mip ), 0, 0, static_cast<GLsizei>( span._width ),
                                         static_cast<GLsizei>( span._height ), glFormat, glType, pPixels );
                    }
                }
                glBindTexture( GL_TEXTURE_2D, 0 );
            }
            else
            {
                // 배열 · 큐브는 DSA 의 3D 창(z = 면)으로 올린다. 큐브 맵도 DSA 에서는 면이 z 다. DSA 업로드도 걸린 GL_PIXEL_UNPACK_BUFFER 를 읽는다.
                for ( uint32 mip = 0; mip < mipCount; ++mip )
                {
                    const RHITextureMipSpan& span    = upload.getMip( mip );
                    const void*              pPixels = toGlBufferOffset( staging.getOffsetBytes() + span._offsetBytes );
                    if ( bCompressed )
                    {
                        glCompressedTextureSubImage3D( pRecord->_texture, static_cast<GLint>( span._mip ), 0, 0, static_cast<GLint>( arraySlice ),
                                                       static_cast<GLsizei>( span._width ), static_cast<GLsizei>( span._height ), 1, glInternal,
                                                       static_cast<GLsizei>( span._sizeBytes ), pPixels );
                    }
                    else
                    {
                        glTextureSubImage3D( pRecord->_texture, static_cast<GLint>( span._mip ), 0, 0, static_cast<GLint>( arraySlice ),
                                             static_cast<GLsizei>( span._width ), static_cast<GLsizei>( span._height ), 1, glFormat, glType, pPixels );
                    }
                }
            }
        }
        // 펜스가 링 구간의 회수 시점이다 — 워터마크가 이 시리얼을 지나면 구간이 돌아온다.
        const uint64 serial = endTransfer();
        _stagingRing._allocator.markSubmitted( std::move( staging ), serial );
        pRecord->_transferSerials.recordWrite( serial );
        return _transferSerials.makeAccepted( serial );
    }

    RHITransferSubmit OpenGLRHIDevice::submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload )
    {
        const RHITextureHandle                texture = upload.getTexture();
        const RHITextureRegionUploadDesc&     desc    = upload.getRegion();
        OpenGLRHIDevice::OpenGLTextureRecord* pRecord = resolveTexture( texture );
        if ( pRecord == nullptr || pRecord->_texture == 0 ) // 공용 입구가 서술로 이미 봤다. 그 사이 놓인 핸들만 여기 온다
            return RHITransferSubmit::makeRejected();
        const uint32 rowBytes = upload.getRowBytes(); // 형식 · 범위 · 바이트는 공용 입구가 봤다(RHICheckedTextureRegionUpload)

        // 전체 업로드와 같은 링 · 같은 가드를 쓴다. `desc._sizeBytes` 가 더 커도 구간의 행만 복사한다(행은 빈틈없이 `rowBytes`).
        const uint64          stagedBytes = static_cast<uint64>( rowBytes ) * desc._height;
        RHIStagingSpan        staging{};
        const RHISubmitResult allocation = allocateStagingSpan( _stagingRing, stagedBytes, "submitTextureRegionUpload", staging );
        if ( allocation != RHISubmitResult::Accepted )
            return RHITransferSubmit::fromUnaccepted( allocation );
        Memory::copy( _stagingRing.getBytes( staging ), desc._pData, static_cast<size_t>( stagedBytes ) );

        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
        {
            _stagingRing._allocator.free( std::move( staging ) );
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.SubmitTextureRegionUploadGLContextCould", "submitTextureRegionUpload: the GL context could not be acquired; submit again later" );
            return RHITransferSubmit::makeBusy();
        }
        const OpenGLFormatRow& formatRow = getFormatRow( pRecord->_format );
        const GLenum           glFormat  = formatRow._pixelFormat;
        const GLenum           glType    = formatRow._pixelType;
        {
            const ScopedStagingUnpack unpack( _stagingRing.getBuffer( staging ) );
            const void*               pPixels = toGlBufferOffset( staging.getOffsetBytes() );
            if ( pRecord->_target == GL_TEXTURE_2D )
            {
                glBindTexture( GL_TEXTURE_2D, pRecord->_texture );
                glTexSubImage2D( GL_TEXTURE_2D, static_cast<GLint>( desc._mip ), static_cast<GLint>( desc._x ), static_cast<GLint>( desc._y ),
                                 static_cast<GLsizei>( desc._width ), static_cast<GLsizei>( desc._height ), glFormat, glType, pPixels );
                glBindTexture( GL_TEXTURE_2D, 0 );
            }
            else
            {
                // 배열 · 큐브는 전체 업로드와 같은 DSA 3D 창(z = 면)이다.
                glTextureSubImage3D( pRecord->_texture, static_cast<GLint>( desc._mip ), static_cast<GLint>( desc._x ), static_cast<GLint>( desc._y ),
                                     static_cast<GLint>( desc._arraySlice ), static_cast<GLsizei>( desc._width ), static_cast<GLsizei>( desc._height ), 1, glFormat,
                                     glType, pPixels );
            }
        }
        const uint64 serial = endTransfer();
        _stagingRing._allocator.markSubmitted( std::move( staging ), serial );
        pRecord->_transferSerials.recordWrite( serial );
        return _transferSerials.makeAccepted( serial );
    }

    AsyncLoadState OpenGLRHIDevice::pollTransfer( RHITransferTicket ticket )
    {
        // 컨텍스트를 기다리며 빌리지 않는다(계약 4) — 이미 쥐었거나 비어 있을 때만 펜스를 본다. 다른 스레드가 쥐었으면 그쪽이 올린 워터마크를 다음 폴링이 본다.
        return RHITextureTransferUtil::pollTransfer( _transferSerials, ticket, [this]()
        { return tryRetireFinishedTransfers(); } );
    }

    bool OpenGLRHIDevice::takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes )
    {
        return RHITextureTransferUtil::takeReadback( pollTransfer( ticket ), _readbackTable, ticket, getBackendName(), [this, &outBytes]( RHIStagingSpan& span )
        {
            // 펜스가 지났으므로 GPU 가 구간에 쓴 바이트가 COHERENT 매핑에 보인다. 복사는 컨텍스트 밖에서 하고, 다 읽은 구간을 링에 돌려준다.
            outBytes.resize( static_cast<size_t>( span.getSizeBytes() ) );
            Memory::copy( outBytes.data(), _readbackRing.getBytes( span ), static_cast<size_t>( span.getSizeBytes() ) );
            RHITextureTransferUtil::releaseTakenReadback( _readbackRing._allocator, std::move( span ) );
            return true;
        } );
    }

    void OpenGLRHIDevice::discardTextureReadback( RHITransferTicket ticket )
    {
        // Pending 이면 GPU 가 아직 구간에 쓰는 중이다 — 구간은 이 티켓의 펜스가 지난 뒤에 돌아온다(Vulkan · DX12 와 같은 꼬리).
        RHITextureTransferUtil::discardReadback( _transferSerials, _readbackTable, ticket, [this, ticket]( RHIStagingSpan& span )
        { RHITextureTransferUtil::releaseDiscardedReadback( _readbackRing._allocator, std::move( span ), _transferSerials, ticket._serial ); } );
    }

    RHITransferSubmit OpenGLRHIDevice::submitTextureReadbackNative( const RHICheckedTextureReadback& checked )
    {
        const RHITextureHandle                texture   = checked.getTexture();
        const RHITextureMipSpan&              outLayout = checked.getLayout();
        OpenGLRHIDevice::OpenGLTextureRecord* pRecord   = resolveTexture( texture );
        if ( pRecord == nullptr || pRecord->_texture == 0 ) // 공용 입구가 서술로 이미 봤다. 그 사이 놓인 핸들만 여기 온다
            return RHITransferSubmit::makeRejected();
        // 밉 · 면 · 배치는 공용 입구가 봤다(RHICheckedTextureReadback). 깊이는 깊이 성분만 0..1 float32 로 읽는다(kRHIDepthReadbackFormat). 스텐실은 버린다.
        const uint32           mip         = checked.getMip();
        const uint32           arraySlice  = checked.getArraySlice();
        const bool             bDepth      = checked.isDepth();
        const OpenGLFormatRow& formatRow   = getFormatRow( pRecord->_format );
        const GLenum           pixelFormat = bDepth ? GL_DEPTH_COMPONENT : formatRow._pixelFormat;
        const GLenum           pixelType   = bDepth ? GL_FLOAT : formatRow._pixelType;

        // 결과는 되읽기 링 구간으로 받는다. 링보다 큰 읽기 하나는 링이 빌 때 혼자 일회성 버퍼로, 단독 상한까지 넘으면 Rejected, 앞선 되읽기를 아직 가져가지 않아 차 있으면 Busy 다
        // (allocateStagingSpan 이 이유를 로그로 남긴다).
        RHIStagingSpan        readback{};
        const RHISubmitResult allocation = allocateStagingSpan( _readbackRing, outLayout._sizeBytes, "submitTextureReadback", readback );
        if ( allocation != RHISubmitResult::Accepted )
            return RHITransferSubmit::fromUnaccepted( allocation );

        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
        {
            _readbackRing._allocator.free( std::move( readback ) );
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.SubmitTextureReadbackGLContextCould", "submitTextureReadback: the GL context could not be acquired; submit again later" );
            return RHITransferSubmit::makeBusy();
        }
        // 컨텍스트를 빌린 동안에는 읽기 명령(링 PBO 오프셋)과 펜스만 낸다 — GPU 가 끝나기를 기다리지 않는다. 앞서 낸 명령 뒤에 실행되므로 앞서 제출된 쓰기가 보인다(계약 3).
        // 바이트는 펜스가 지난 뒤 takeTextureReadback 이 컨텍스트 밖에서 복사한다. 2D 도 DSA 3D 창(z = 0)으로 읽어 텍스처 바인딩을 건드리지 않는다.
        {
            const ScopedStagingPack pack( _readbackRing.getBuffer( readback ) );
            void*                   pPixels     = toGlBufferOffset( readback.getOffsetBytes() );
            const GLsizei           bufferBytes = static_cast<GLsizei>( readback.getSizeBytes() );
            if ( RHIFormatInfo::isBlockCompressed( pRecord->_format ) )
            {
                glGetCompressedTextureSubImage( pRecord->_texture, static_cast<GLint>( mip ), 0, 0, static_cast<GLint>( arraySlice ),
                                                static_cast<GLsizei>( outLayout._width ), static_cast<GLsizei>( outLayout._height ), 1, bufferBytes, pPixels );
            }
            else
            {
                glGetTextureSubImage( pRecord->_texture, static_cast<GLint>( mip ), 0, 0, static_cast<GLint>( arraySlice ), static_cast<GLsizei>( outLayout._width ),
                                      static_cast<GLsizei>( outLayout._height ), 1, pixelFormat, pixelType, bufferBytes, pPixels );
            }
        }
        const uint64 serial = endTransfer();
        _readbackTable.add( serial, std::move( readback ) );
        return _transferSerials.makeAccepted( serial );
    }

    void OpenGLRHIDevice::setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName )
    {
        const OpenGLRHIDevice::OpenGLTextureRecord* pRecord = resolveTexture( texture );
        if ( pRecord == nullptr || pRecord->_texture == 0 )
            return;
        // KHR_debug(GL 4.3 코어) — 이벤트 표지 glPushDebugGroup 과 같은 확장이다.
        const string_view name = pName;
        glObjectLabel( GL_TEXTURE, pRecord->_texture, static_cast<GLsizei>( name.size() ), name.data() );
    }

    // 길이 유지(긴 함수 정리 기준): 텍스처 생성 · 저장소 할당 · 매개변수 · 초기 데이터의 순서가 곧 의미라 나누지 않는다.
    RHITextureHandle OpenGLRHIDevice::createTextureNative( const RHITextureDesc& desc )
    {
        if ( _bInitialized == SW_FALSE )
            return nullptr;

        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
            return nullptr; // 컨텍스트 없이 glGenTextures 를 부르면 이름 0 의 텍스처가 성공으로 나간다
        const uint32           mipLevels        = desc._mipLevels;
        const OpenGLFormatRow& formatRow        = getFormatRow( desc._format );
        const GLenum           glInternalFormat = formatRow._internalFormat;
        const bool             bDepth           = desc._bIsDepthStencil || desc._format == RHIFormat::D24_UNORM_S8_UINT;
        const bool             bMultisample     = desc._sampleCount > 1; // 밉 하나 · 면 하나의 Texture2D 뿐이다(`isSampleCountValid`)
        const GLenum           surfaceTarget    = bMultisample ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
        const GLenum           target           = ( desc._dimension == RHITextureDimension::TextureCube )    ? GL_TEXTURE_CUBE_MAP
                                                : ( desc._dimension == RHITextureDimension::Texture2DArray ) ? GL_TEXTURE_2D_ARRAY
                                                                                                             : surfaceTarget;

        GLuint glTexture{ 0 };
        glGenTextures( 1, &glTexture );
        glBindTexture( target, glTexture );

        if ( bMultisample )
        {
            // 샘플 자리를 고정한다 — 색 첨부와 깊이 첨부의 자리 설정이 다르면 FBO 가 불완전하다. https://registry.khronos.org/OpenGL-Refpages/gl4/html/glTexStorage2DMultisample.xhtml
            glTexStorage2DMultisample( target, static_cast<GLsizei>( desc._sampleCount ), glInternalFormat, static_cast<GLsizei>( desc._width ), static_cast<GLsizei>( desc._height ), GL_TRUE );
        }
        else if ( target == GL_TEXTURE_2D_ARRAY )
        {
            glTexStorage3D( GL_TEXTURE_2D_ARRAY, static_cast<GLsizei>( mipLevels ), glInternalFormat, static_cast<GLsizei>( desc._width ),
                            static_cast<GLsizei>( desc._height ), static_cast<GLsizei>( desc._arraySize ) );
        }
        else if ( target == GL_TEXTURE_CUBE_MAP || glad_glTexStorage2D != nullptr )
        {
            // 큐브 맵의 저장소는 2D 와 같은 호출 하나로 면 여섯이 잡힌다.
            glTexStorage2D( target, static_cast<GLsizei>( mipLevels ), glInternalFormat, static_cast<GLsizei>( desc._width ), static_cast<GLsizei>( desc._height ) );
        }
        else
        {
            glTexImage2D( GL_TEXTURE_2D, 0, static_cast<GLint>( glInternalFormat ),
                          static_cast<GLsizei>( desc._width ), static_cast<GLsizei>( desc._height ),
                          0, formatRow._pixelFormat, formatRow._pixelType, nullptr );
        }

        // 멀티샘플 텍스처는 샘플러 매개변수를 받지 않는다(GL_INVALID_ENUM).
        if ( bDepth && bMultisample == false )
        {
            glTexParameteri( target, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
            glTexParameteri( target, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
            glTexParameteri( target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
            glTexParameteri( target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
            glTexParameteri( target, GL_TEXTURE_COMPARE_MODE, GL_NONE );
            glTexParameteri( target, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT );
        }
        else if ( bMultisample == false )
        {
            const GLint minFilter = ( mipLevels > 1 ) ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
            glTexParameteri( target, GL_TEXTURE_MIN_FILTER, minFilter );
            glTexParameteri( target, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
            glTexParameteri( target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
            glTexParameteri( target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
        }
        glBindTexture( target, 0 );

        OpenGLRHIDevice::OpenGLTextureRecord record{};
        record._texture        = glTexture;
        record._width          = desc._width;
        record._height         = desc._height;
        record._mipLevels      = mipLevels;
        record._format         = desc._format;
        record._internalFormat = static_cast<uint32>( glInternalFormat );
        record._target         = static_cast<uint32>( target );
        record._arraySize      = desc._arraySize;
        record._dimension      = desc._dimension;
        record._info           = RHITextureInfo::fromDesc( desc );
        record._bDepthStencil  = bDepth ? 1 : 0;
        record._reserved       = 0;

        // 복사 · 블릿 원본/대상용 FBO — 컬러 렌더 타깃의 0 번 면 하나(copyTexture · blitToBackBuffer 가 읽는다). 렌더 패스는
        // 합성 FBO(ensureCompositeFboMrt)만 쓰므로 면마다 · 깊이용 FBO 는 만들지 않는다.
        if ( desc._bIsRenderTarget && bDepth == false )
        {
            GLuint fbo{ 0 };
            glGenFramebuffers( 1, &fbo );
            glBindFramebuffer( GL_FRAMEBUFFER, fbo );
            OpenGLRHIDevice::attachTextureToFramebuffer( GL_COLOR_ATTACHMENT0, record, 0, 0 );
            const GLenum status = glCheckFramebufferStatus( GL_FRAMEBUFFER );
            glBindFramebuffer( GL_FRAMEBUFFER, 0 );
            if ( status != GL_FRAMEBUFFER_COMPLETE )
            {
                // 복사 FBO 없는 렌더 타깃을 성공으로 내주면 뒤의 복사 · 블릿이 조용히 건너뛴다. 만들기를 실패로 돌린다(Vulkan · DX12 의 뷰 생성 실패와 같다).
                SW_LOG_ERROR_ID( "OpenGLRHIDevice.CreateTextureFBOIncompleteStatus", "createTexture: the copy FBO of a %#x%# render target is incomplete (status=%#); the texture is not created",
                                 desc._width, desc._height, static_cast<uint32>( status ) );
                deleteTextureNames( fbo, glTexture );
                return nullptr;
            }
            record._fbo = fbo;
        }

        return _gpuTextures.insert( record );
    }

    bool OpenGLRHIDevice::destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased )
    {
        if ( texture == nullptr )
            return false;

        // 합성 FBO 표는 컨텍스트를 쥔 스레드만 만진다(가드가 곧 표의 잠금이다). 못 쥐면 표를 건드리지 않고 이 텍스처를 놓지 못한 채로 알린다.
        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
        {
            SW_LOG_ERROR_ID( "OpenGLRHIDevice.DestroyTextureNoContext", "destroyTexture: the GL context could not be acquired; texture %# is not released", texture.getPacked() );
            return false;
        }
        OpenGLRHIDevice::OpenGLTextureRecord owned;
        if ( _gpuTextures.take( texture, owned ) == false )
            return false;

        for ( auto compIt = _mapCompositeFbo.begin(); compIt != _mapCompositeFbo.end(); )
        {
            bool bUsesTexture = ( compIt->first._depth == texture );
            for ( uint32 colorIndex = 0; colorIndex < compIt->first._colorCount && bUsesTexture == false; ++colorIndex )
            {
                bUsesTexture = ( compIt->first._arrColor[colorIndex] == texture );
            }

            if ( bUsesTexture )
            {
                GLuint fbo = compIt->second;
                if ( fbo != 0 )
                    glDeleteFramebuffers( 1, &fbo );
                compIt = _mapCompositeFbo.erase( compIt );
            }
            else
            {
                ++compIt;
            }
        }

        const GLuint fboName     = owned._fbo;
        const GLuint textureName = owned._texture;

        _bindless.releaseOwnedBy( texture );

        auto releaseCb = [fboName, textureName]()
        { deleteTextureNames( fboName, textureName ); };
        outReleased._release = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, releaseCb );
        return true;
    }

    bool OpenGLRHIDevice::describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const
    {
        const OpenGLRHIDevice::OpenGLTextureRecord* const pRecord = resolveTexture( texture );
        if ( pRecord == nullptr || pRecord->_texture == 0 )
            return false;
        outInfo                       = pRecord->_info;
        outInfo._bFirstUploadComplete = _transferSerials.isFirstUploadComplete( pRecord->_transferSerials ) ? SW_TRUE : SW_FALSE;
        return true;
    }

    // bindless 등록표는 번호 → 핸들이고 텍스처 · 버퍼 이름은 기록 때 푼다 — 등록 · 해제에는 GL 컨텍스트가 필요 없다.
    RHITextureSRVIndex OpenGLRHIDevice::registerBindlessTextureNative( RHITextureHandle texture )
    {
        return RHITextureSRVIndex{ _bindless.registerTexture( texture ) };
    }

    RHIBufferSRVIndex OpenGLRHIDevice::registerBindlessBufferSRVNative( RHIBufferHandle buffer )
    {
        // 이름이 아니라 레코드를 본다. 등록은 컨텍스트 없이 오고, 아직 만들지 않은 버퍼(`OpenGLRHIDevice::createGlBuffer`)도 받는다.
        if ( resolveGlBufferSize( buffer ) == 0 )
            return kInvalidDescriptorIndex;
        return RHIBufferSRVIndex{ _bindless.registerBuffer( RHIBindlessResourceEntry{ buffer } ) };
    }

    RHIBufferSRVIndex OpenGLRHIDevice::registerBindlessBufferSRVNative( const RHIBufferSlice& slice )
    {
        RHIBindlessResourceEntry record{};
        record._buffer      = slice._buffer;
        record._sliceOffset = slice._offset;
        record._sliceSize   = slice._size;
        return RHIBufferSRVIndex{ _bindless.registerBuffer( record ) };
    }

    bool OpenGLRHIDevice::unregisterBindlessResourceNative( RHIBufferSRVIndex index )
    {
        return _bindless.unregisterBuffer( index );
    }

    bool OpenGLRHIDevice::rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        // 기록 때 번호를 텍스처 이름으로 풀므로 등록표 값만 바꾼다(다음 바인딩부터 새 텍스처).
        return _bindless.rebindTexture( index, texture );
    }

    RHITextureSRVIndex OpenGLRHIDevice::reserveBindlessTextureIndexNative()
    {
        return RHITextureSRVIndex{ _bindless.reserveTextureIndex() };
    }

    bool OpenGLRHIDevice::activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )
    {
        return _bindless.activateReservedTexture( index, texture );
    }

    bool OpenGLRHIDevice::unregisterBindlessTextureNative( RHITextureSRVIndex index )
    {
        return _bindless.unregisterTexture( index );
    }

    RHIUnorderedAccessIndex OpenGLRHIDevice::registerBindlessBufferUAVNative( RHIBufferHandle buffer )
    {
        if ( resolveGlBufferSize( buffer ) == 0 ) // SRV 등록과 같다 — 아직 만들지 않은 버퍼도 받는다
            return kInvalidDescriptorIndex;
        return RHIUnorderedAccessIndex{ _bindless.registerUAV( RHIBindlessResourceEntry{ buffer } ) };
    }

    RHIUnorderedAccessIndex OpenGLRHIDevice::registerBindlessTextureUAVNative( RHITextureHandle texture )
    {
        RHIBindlessResourceEntry record{};
        record._texture = texture;
        return RHIUnorderedAccessIndex{ _bindless.registerUAV( record ) };
    }

    bool OpenGLRHIDevice::unregisterBindlessUAVNative( RHIUnorderedAccessIndex index )
    {
        return _bindless.unregisterUAV( index ); // 이중 해제는 등록표가 막는다(같은 번호가 빈 목록에 두 번 들어가지 않는다)
    }

    RHIPipelineStateHandle OpenGLRHIDevice::createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages )
    {
        if ( _bInitialized == SW_FALSE )
            return nullptr;

        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
            return nullptr;
        OpenGLRHIDevice::OpenGLPipelineStateRecord record{};

        // 셰이더 컴파일 · 정점 리플렉션은 앞단(`IRHIDevice::createPipelineState`)이 끝냈다. 여기서는 SPIR-V 를 특수화하고 링크만 한다.
        const RHICompiledShaderStage& vsStage         = stages._vertex;
        const RHICompiledShaderStage& psStage         = stages._pixel;
        const bool                    bHasPixelShader = stages._pixel.isPresent();
        if ( stages._vertex.isPresent() )
        {
            if ( hasGlSPIRV() == false )
                return nullptr;

            const uint64 cacheKey = RHIProgramBinaryTable::computeProgramKey( _programDriverHash, { &vsStage, &psStage, &stages._geometry, &stages._hull, &stages._domain } );
            record._program       = loadCachedProgram( cacheKey );
            if ( record._program == 0 )
            {
                // 스테이지(정점 · 픽셀 · 지오메트리 · 헐 · 도메인)는 같은 SPIR-V 경로로 특수화해 프로그램에 붙인다. 하나라도 실패하면 프로그램을 만들지 않는다.
                const MonotonicNanoseconds buildStart = MonotonicClock::now();
                GLuint                     arrShader[5]{};
                uint32                     shaderCount{ 0 };
                const auto                 addStage = [&]( GLenum stage, const RHICompiledShaderStage& stageDesc, const utf8* pStageName, string_view path )
                {
                    const GLuint shader = compileSPIRVShader( stage, stageDesc, pStageName, path );
                    if ( shader == 0 )
                        return false;
                    arrShader[shaderCount++] = shader;
                    return true;
                };
                bool bStagesReady = addStage( GL_VERTEX_SHADER, vsStage, "vertex", desc._vertexShaderPath );
                if ( bStagesReady && bHasPixelShader )
                    bStagesReady = addStage( GL_FRAGMENT_SHADER, psStage, "pixel", desc._pixelShaderPath );
                if ( bStagesReady && stages._geometry.isPresent() )
                    bStagesReady = addStage( GL_GEOMETRY_SHADER, stages._geometry, "geometry", desc._vertexShaderPath );
                if ( bStagesReady && stages._hull.isPresent() )
                {
                    bStagesReady = addStage( GL_TESS_CONTROL_SHADER, stages._hull, "hull", desc._vertexShaderPath ) &&
                                   addStage( GL_TESS_EVALUATION_SHADER, stages._domain, "domain", desc._vertexShaderPath );
                }
                if ( bStagesReady )
                {
                    GLuint program = glCreateProgram();
                    for ( uint32 shaderIndex = 0; shaderIndex < shaderCount; ++shaderIndex )
                    {
                        glAttachShader( program, arrShader[shaderIndex] );
                    }
                    StringBuilder<constant::buffer::kMax512> linkLabel;
                    linkLabel.appendFormat( "Graphics (%# / %#)", desc._vertexShaderPath, desc._pixelShaderPath );
                    if ( linkProgram( program, linkLabel.c_str() ) )
                    {
                        record._program = program;
                        storeProgramBinary( cacheKey, program );
                        ++_programBuiltCount;
                        _programBuildTime += MonotonicClock::now() - buildStart;
                    }
                }
                for ( uint32 shaderIndex = 0; shaderIndex < shaderCount; ++shaderIndex )
                {
                    glDeleteShader( arrShader[shaderIndex] );
                }
            }
        }

        if ( record._program == 0 )
            return nullptr;

        record._vertexLayout = RHIVertexLayout{ stages._vertexSlotMask, desc._meshVertexFormat };
        record._topology     = stages._hull.isPresent() ? RHIPrimitiveTopology::PatchList3 : desc._topology;
        record._renderState  = desc._renderState;

        return _pipelineStates.insert( record );
    }

    RHIPipelineStateHandle OpenGLRHIDevice::createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label )
    {
        if ( _bInitialized == SW_FALSE )
            return nullptr;

        const ScopedOpenGLContext contextScope( this );
        if ( contextScope.isHeld() == false )
            return nullptr;
        OpenGLRHIDevice::OpenGLPipelineStateRecord record{};
        if ( hasGlSPIRV() == false )
            return nullptr;
        const uint64 cacheKey = RHIProgramBinaryTable::computeProgramKey( _programDriverHash, { &computeStage } );
        record._program       = loadCachedProgram( cacheKey );
        if ( record._program == 0 )
        {
            const MonotonicNanoseconds buildStart    = MonotonicClock::now();
            const GLuint               computeShader = compileSPIRVShader( GL_COMPUTE_SHADER, computeStage, "compute", label );
            if ( computeShader == 0 )
                return nullptr;
            GLuint program = glCreateProgram();
            glAttachShader( program, computeShader );
            if ( linkProgram( program, "Compute shader" ) )
            {
                record._program = program;
                storeProgramBinary( cacheKey, program );
                ++_programBuiltCount;
                _programBuildTime += MonotonicClock::now() - buildStart;
            }
            glDeleteShader( computeShader );
        }
        if ( record._program == 0 )
            return nullptr;

        return _pipelineStates.insert( record );
    }

    uint32 OpenGLRHIDevice::loadCachedProgram( uint64 key )
    {
        uint32        binaryFormat{ 0 };
        vector<uint8> binary;
        if ( _listProgramBinaryFormat.empty() || _programBinaries.tryGet( key, binaryFormat, binary ) == false )
            return 0;
        // 모르는 형식을 올리면 GL_INVALID_ENUM(디버그 출력 오류)이라 먼저 거른다. 아는 형식인데 드라이버가 거절하면 오류 없이 LINK_STATUS 만 false 다.
        // https://registry.khronos.org/OpenGL/extensions/ARB/ARB_get_program_binary.txt
        const MonotonicNanoseconds loadStart = MonotonicClock::now();
        GLuint                     program{ 0 };
        GLint                      isLinked{ GL_FALSE };
        if ( VectorUtil::contains( _listProgramBinaryFormat, binaryFormat ) )
        {
            program = glCreateProgram();
            glProgramParameteri( program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE );
            glProgramBinary( program, static_cast<GLenum>( binaryFormat ), binary.data(), static_cast<GLsizei>( binary.size() ) );
            glGetProgramiv( program, GL_LINK_STATUS, &isLinked );
        }
        if ( isLinked == GL_TRUE )
        {
            ++_programCachedCount;
            _programCachedTime += MonotonicClock::now() - loadStart;
            return program;
        }
        if ( program != 0 )
            glDeleteProgram( program );
        _programBinaries.remove( key );
        SW_LOG_INFO_ID( "OpenGL.ProgramBinaryRejected", "드라이버가 캐시한 프로그램 바이너리를 거절했습니다(형식 %#) - SPIR-V 로 짓습니다.", binaryFormat );
        return 0;
    }

    void OpenGLRHIDevice::storeProgramBinary( uint64 key, uint32 program )
    {
        if ( _listProgramBinaryFormat.empty() )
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
        _programBinaries.store( key, static_cast<uint32>( binaryFormat ), std::move( binary ) );
    }

    bool OpenGLRHIDevice::destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased )
    {
        OpenGLRHIDevice::OpenGLPipelineStateRecord* pRecordPointer = _pipelineStates.find( pso );
        if ( pRecordPointer == nullptr )
            return false;

        OpenGLRHIDevice::OpenGLPipelineStateRecord& record  = *pRecordPointer;
        const GLuint                                program = record._program;
        const GLuint                                vao     = record._vao;
        _pipelineStates.erase( pso );

        if ( program == 0 && vao == 0 )
            return true;

        auto releaseCb = [program, vao]()
        {
            if ( program != 0 )
            {
                GLuint name = program;
                glDeleteProgram( name );
            }
            if ( vao != 0 )
            {
                GLuint name = vao;
                glDeleteVertexArrays( 1, &name );
            }
        };
        outReleased._release = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, releaseCb );
        return true;
    }

    bool OpenGLRHIDevice::linkProgram( uint32 program, const utf8* pLabel )
    {
        GLint isLinked{ 0 };
        {
            // 드라이버 링크(상태를 묻는 데서 기다린다)가 정지 시한보다 길 수 있다 — 일하는 중임을 간격마다 알린다.
            StringBuilder<constant::buffer::kMax256> what;
            what.appendFormat( "%# program link", pLabel );
            const ScopedProgressReport progress{ what.toString() };
            // 링크 전에 켜야 뒤의 glGetProgramBinary 가 바이너리를 낸다.
            glProgramParameteri( program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE );
            glLinkProgram( program );
            glGetProgramiv( program, GL_LINK_STATUS, &isLinked );
        }
        if ( isLinked == GL_TRUE )
            return true;

        GLchar arrInfoLog[constant::buffer::kMax1024];
        glGetProgramInfoLog( program, sizeof( arrInfoLog ), nullptr, arrInfoLog );
        SW_LOG_ERROR_ID( "OpenGLRHIDevice.ProgramLinkFailed", "%# program link failed: %#", pLabel, arrInfoLog );
        glDeleteProgram( program );
        return false;
    }
} // namespace sw
