#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/WebGPUShaderContainer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"

namespace sw
{
    namespace
    {
        struct WebGPUShaderContainerInternal
        {
            /** @brief 머리를 읽고 SPIR-V · WGSL 구간을 찾습니다. 크기가 꾸러미 밖이면 false 입니다(`skipBytes` 가 남은 바이트로 견준다). */
            [[nodiscard]] static bool locate( vector_reference<const uint8> bytes, vector_reference<const uint8>& outSPIRV, vector_reference<const uint8>& outWgsl )
            {
                ByteReader reader{ bytes.data(), bytes.size() };
                if ( WebGPUShaderContainer::kFormat.check( reader ).has_value() == false )
                    return false;
                const uint32 spirvSize   = reader.readUint32();
                const size_t spirvOffset = reader.getOffset();
                if ( reader.hasFailed() || reader.skipBytes( spirvSize ) == false )
                    return false;
                const uint32 wgslSize   = reader.readUint32();
                const size_t wgslOffset = reader.getOffset();
                if ( reader.hasFailed() || reader.skipBytes( wgslSize ) == false )
                    return false;
                outSPIRV = bytes.subspan( spirvOffset, spirvSize );
                outWgsl  = bytes.subspan( wgslOffset, wgslSize );
                return true;
            }

            /** @brief `@<name>(N)` 의 N 을 읽습니다. 맞지 않으면 false 이고 @p inoutCursor 는 그대로입니다. */
            [[nodiscard]] static bool readAttribute( TextCursor& inoutCursor, string_view name, uint32& outValue )
            {
                TextCursor cursor = inoutCursor;
                cursor.skipSpace();
                if ( cursor.consume( name ) == false )
                    return false;
                cursor.skipSpace();
                if ( cursor.consume( '(' ) == false )
                    return false;
                cursor.skipSpace();
                uint64      value{ 0 };
                string_view rest;
                if ( StringUtil::parseDecimalPrefix( cursor.getRest(), value, rest, std::numeric_limits<uint32>::max() ) == false )
                    return false;
                cursor.setPosition( cursor.getText().size() - rest.size() );
                cursor.skipSpace();
                if ( cursor.consume( ')' ) == false )
                    return false;
                outValue    = static_cast<uint32>( value );
                inoutCursor = cursor;
                return true;
            }

            /** @brief `texture_` 뒤 꼬리 하나의 차원 · 다중 표본입니다. */
            struct TextureShapeRow
            {
                string_view                               _suffix;
                WebGPUShaderContainer::Binding::Dimension _dimension;
                uint8                                     _bMultisample;
            };
            // https://www.w3.org/TR/WGSL/#sampled-texture-type · #multisampled-texture-type · #texture-depth · #texture-storage
            static constexpr TextureShapeRow kArrTextureShape[] = {
                {             "1d",        WebGPUShaderContainer::Binding::Dimension::D1, SW_FALSE},
                {             "2d",        WebGPUShaderContainer::Binding::Dimension::D2, SW_FALSE},
                {       "2d_array",   WebGPUShaderContainer::Binding::Dimension::D2Array, SW_FALSE},
                {             "3d",        WebGPUShaderContainer::Binding::Dimension::D3, SW_FALSE},
                {           "cube",      WebGPUShaderContainer::Binding::Dimension::Cube, SW_FALSE},
                {     "cube_array", WebGPUShaderContainer::Binding::Dimension::CubeArray, SW_FALSE},
                {"multisampled_2d",        WebGPUShaderContainer::Binding::Dimension::D2,  SW_TRUE},
            };

            /** @brief `texture_` 뒤 꼬리 @p suffix 의 차원을 채웁니다. 모르는 꼬리면 false 입니다. */
            [[nodiscard]] static bool readTextureShape( string_view suffix, WebGPUShaderContainer::Binding& inoutBinding )
            {
                for ( const TextureShapeRow& row : kArrTextureShape )
                {
                    if ( row._suffix != suffix )
                        continue;
                    inoutBinding._dimension    = row._dimension;
                    inoutBinding._bMultisample = row._bMultisample;
                    return true;
                }
                return false;
            }

            /** @brief `<a>` · `<a, b>` 꼴의 형식 인자를 읽습니다(둘째는 없어도 된다). 꺾쇠로 열고 닫지 않으면 false 입니다. */
            [[nodiscard]] static bool readTemplateArguments( TextCursor& inoutCursor, string_view& outFirst, string_view& outSecond )
            {
                inoutCursor.skipSpace();
                if ( inoutCursor.consume( '<' ) == false )
                    return false;
                inoutCursor.skipSpace();
                outFirst = inoutCursor.readIdentifier();
                inoutCursor.skipSpace();
                if ( inoutCursor.consume( ',' ) )
                {
                    inoutCursor.skipSpace();
                    outSecond = inoutCursor.readIdentifier();
                    inoutCursor.skipSpace();
                }
                return outFirst.empty() == false && inoutCursor.consume( '>' );
            }

            /** @brief 표본 형식 이름(f32 · i32 · u32)을 읽습니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool readSampleType( string_view name, WebGPUShaderContainer::Binding::SampleType& outType )
            {
                if ( name == "f32" )
                    outType = WebGPUShaderContainer::Binding::SampleType::Float;
                else if ( name == "i32" )
                    outType = WebGPUShaderContainer::Binding::SampleType::SignedInt;
                else if ( name == "u32" )
                    outType = WebGPUShaderContainer::Binding::SampleType::UnsignedInt;
                else
                    return false;
                return true;
            }

            /** @brief 저장 텍스처 접근 이름(read · write · read_write)을 읽습니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool readAccess( string_view name, WebGPUShaderContainer::Binding::Access& outAccess )
            {
                if ( name == "read" )
                    outAccess = WebGPUShaderContainer::Binding::Access::Read;
                else if ( name == "write" )
                    outAccess = WebGPUShaderContainer::Binding::Access::Write;
                else if ( name == "read_write" )
                    outAccess = WebGPUShaderContainer::Binding::Access::ReadWrite;
                else
                    return false;
                return true;
            }

            /** @brief 자원 형식(주소 공간 없는 `var`) 하나를 읽습니다. 샘플러 · 텍스처 · 깊이 텍스처 · 저장 텍스처가 아니면 false 입니다. */
            [[nodiscard]] static bool readHandleType( TextCursor& inoutCursor, WebGPUShaderContainer::Binding& inoutBinding )
            {
                using Type                 = WebGPUShaderContainer::Binding::Type;
                const string_view typeName = inoutCursor.readIdentifier();
                if ( typeName == "sampler" || typeName == "sampler_comparison" )
                {
                    inoutBinding._type = typeName == "sampler" ? Type::Sampler : Type::ComparisonSampler;
                    return true;
                }
                constexpr string_view kDepthPrefix   = "texture_depth_";
                constexpr string_view kStoragePrefix = "texture_storage_";
                constexpr string_view kTexturePrefix = "texture_";
                string_view           first;
                string_view           second;
                if ( StringUtil::startsWith( typeName, kDepthPrefix ) )
                {
                    inoutBinding._type = Type::DepthTexture;
                    return readTextureShape( typeName.substr( kDepthPrefix.size() ), inoutBinding );
                }
                if ( StringUtil::startsWith( typeName, kStoragePrefix ) )
                {
                    inoutBinding._type        = Type::StorageTexture;
                    const bool bRead          = readTextureShape( typeName.substr( kStoragePrefix.size() ), inoutBinding ) && readTemplateArguments( inoutCursor, first, second ) &&
                                                readAccess( second, inoutBinding._access );
                    inoutBinding._texelFormat = first;
                    return bRead;
                }
                if ( StringUtil::startsWith( typeName, kTexturePrefix ) == false )
                    return false;
                inoutBinding._type = Type::Texture;
                return readTextureShape( typeName.substr( kTexturePrefix.size() ), inoutBinding ) && readTemplateArguments( inoutCursor, first, second ) &&
                       readSampleType( first, inoutBinding._sampleType );
            }

            /**
             * @brief `@binding(N)` 뒤의 선언 `var<공간, 접근> 이름 : 형식` 을 읽어 @p inoutBinding 의 종류를 채웁니다. 읽지 못하면 false 입니다.
             * @details https://www.w3.org/TR/WGSL/#var-decls — 주소 공간이 없으면 자원(handle)이다. storage 의 접근을 적지 않으면 read 다.
             */
            [[nodiscard]] static bool readDeclaration( TextCursor& inoutCursor, WebGPUShaderContainer::Binding& inoutBinding )
            {
                inoutCursor.skipSpace();
                if ( inoutCursor.consumeWord( "var" ) == false )
                    return false;
                inoutCursor.skipSpace();
                string_view addressSpace;
                string_view access;
                const bool  bHasAddressSpace = inoutCursor.peek() == '<';
                if ( bHasAddressSpace && readTemplateArguments( inoutCursor, addressSpace, access ) == false )
                    return false;
                inoutCursor.skipSpace();
                if ( inoutCursor.readIdentifier().empty() )
                    return false;
                inoutCursor.skipSpace();
                if ( inoutCursor.consume( ':' ) == false )
                    return false;
                inoutCursor.skipSpace();
                if ( bHasAddressSpace == false )
                    return readHandleType( inoutCursor, inoutBinding );
                if ( addressSpace == "uniform" )
                {
                    inoutBinding._type = WebGPUShaderContainer::Binding::Type::UniformBuffer;
                    return true;
                }
                if ( addressSpace != "storage" )
                    return false;
                if ( access.empty() || access == "read" )
                    inoutBinding._type = WebGPUShaderContainer::Binding::Type::ReadOnlyStorageBuffer;
                else if ( access == "read_write" )
                    inoutBinding._type = WebGPUShaderContainer::Binding::Type::StorageBuffer;
                else
                    return false;
                return true;
            }
        };
    } // namespace

    void WebGPUShaderContainer::pack( vector_reference<const uint8> spirv, string_view wgsl, vector<uint8>& outBytes )
    {
        outBytes.clear();
        outBytes.reserve( sizeof( uint32 ) * 4 + spirv.size() + wgsl.size() );
        kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint32( static_cast<uint32>( spirv.size() ) );
        writer.writeBytes( spirv.data(), spirv.size() );
        writer.writeUint32( static_cast<uint32>( wgsl.size() ) );
        writer.writeBytes( reinterpret_cast<const uint8*>( wgsl.data() ), wgsl.size() );
    }

    bool WebGPUShaderContainer::tryGetSPIRV( vector_reference<const uint8> bytes, vector_reference<const uint8>& outSPIRV )
    {
        vector_reference<const uint8> wgsl;
        return WebGPUShaderContainerInternal::locate( bytes, outSPIRV, wgsl );
    }

    bool WebGPUShaderContainer::tryGetWgsl( vector_reference<const uint8> bytes, string_view& outWgsl )
    {
        vector_reference<const uint8> spirv;
        vector_reference<const uint8> wgsl;
        if ( WebGPUShaderContainerInternal::locate( bytes, spirv, wgsl ) == false )
            return false;
        outWgsl = StringUtil::viewBytes( wgsl );
        return true;
    }

    expected<void> WebGPUShaderContainer::collectBindings( string_view wgsl, vector<Binding>& outListBinding )
    {
        using Internal = WebGPUShaderContainerInternal;
        outListBinding.clear();
        constexpr string_view kGroup   = "@group";
        size_t                position = wgsl.find( kGroup );
        while ( position != string_view::npos )
        {
            TextCursor cursor{ wgsl, position };
            uint32     group = 0;
            Binding    binding{};
            // Tint 는 `@group(0) @binding(N)` 순서로 쓴다(기억) — 다른 순서는 바인딩으로 보지 않는다.
            const bool bGroupZero = Internal::readAttribute( cursor, kGroup, group ) && group == 0;
            if ( bGroupZero && Internal::readAttribute( cursor, "@binding", binding._binding ) )
            {
                if ( Internal::readDeclaration( cursor, binding ) == false )
                    return unexpected( cursor.makeError( "the WGSL group 0 binding is not a known buffer, sampler or texture declaration" ) );
                outListBinding.push_back( binding );
            }
            position = wgsl.find( kGroup, position + kGroup.size() );
        }
        VectorUtil::sortUnique( outListBinding, []( const Binding& lhs, const Binding& rhs )
        { return lhs._binding < rhs._binding; } );
        return {};
    }

    expected<void> WebGPUShaderContainer::validateStorageAccess( string_view wgsl )
    {
        vector<Binding>      listBinding;
        const expected<void> collected = collectBindings( wgsl, listBinding );
        if ( collected.has_value() == false )
            return unexpected( collected.error() );
        for ( const Binding& binding : listBinding )
        {
            const bool bReadWrite = binding._type == Binding::Type::StorageTexture && binding._access == Binding::Access::ReadWrite;
            if ( bReadWrite == false || StringUtil::startsWith( binding._texelFormat, "r32" ) )
                continue;
            StringBuilder<constant::buffer::kMax256> detailBuilder;
            detailBuilder.appendFormat( "binding %#, format %#", binding._binding, binding._texelFormat );
            return unexpected( Error{ Error::Type::InvalidArgument, "WebGPU storage textures are read-write only in r32 formats - read and write different textures", detailBuilder.view() } );
        }
        return {};
    }
} // namespace sw
