#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "sw/config/CookContract.gen.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief `RegisterClassRow::_vulkanTypeMask` 의 종류 비트입니다. 표가 클래스 안 `static constexpr` 라 같은 클래스의 함수를 못 불러 밖에 둔다. */
        constexpr uint32 makeTypeBit( ShaderBindingType type )
        {
            return EnumUtil::bit<uint32>( type );
        }

        /** @brief 레지스터 종류 하나에 딸린 값입니다. */
        struct RegisterClassRow
        {
            const utf8* _pLetter;        ///< HLSL 레지스터 글자(b · t · u · s)
            uint32      _dx12SlotLimit;  ///< DX12 space0 루트 시그니처의 슬롯 수. 0 이면 검사하지 않는다
            uint32      _vulkanTypeMask; ///< Vulkan 세트 0 의 이 범위가 받는 종류 비트
            uint32      _vulkanShift;    ///< Vulkan 세트 0 에서 이 범위가 시작하는 binding(`shaderslot::vk::kBShift` 등). 범위가 없으면 0
        };

        // SPIR-V 는 읽기/쓰기 구조버퍼를 구분하지 않으므로 t/u 범위 모두 StorageBuffer 를 받습니다.
        constexpr uint32 kStorageTypeMask = makeTypeBit( ShaderBindingType::StructuredBuffer ) | makeTypeBit( ShaderBindingType::RwStructuredBuffer );

        /**
         * @brief 한 리소스를 이름공간 키로 만들 때 쓰는 레지스터 종류입니다(DX 기준). 종류는 줄의 주소로 가린다.
         * @details 종류가 이 표의 줄을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 줄을 더할 때 고치는 곳은 멤버 한 줄이다(CommonStructures 의 줄 구조체).
         *          멤버 기본값을 든 구조체의 `constexpr` 상수는 감싼 형식(`ShaderBindingValidatorInternal`) 안에 둘 수 없어 밖에 둔다.
         */
        struct RegisterClasses
        {
            RegisterClassRow _constantBuffer{ "b", shaderslot::kConstantBufferSlotCount, makeTypeBit( ShaderBindingType::ConstantBuffer ), shaderslot::vk::kBShift };
            RegisterClassRow _shaderResource{ "t", shaderslot::kSRVSlotCount, kStorageTypeMask, shaderslot::vk::kTShift };
            RegisterClassRow _unorderedAccess{ "u", shaderslot::kComputeUAVSlotCount, kStorageTypeMask, shaderslot::vk::kUShift };
            RegisterClassRow _sampler{ "s", shaderslot::kStaticSamplerCount, 0, 0 };
            RegisterClassRow _other{ "?", 0, 0, 0 };
        };
        constexpr RegisterClasses kRegisterClasses{};

        /** @brief GL 이름공간 하나입니다. */
        struct GlNamespaceRow
        {
            const utf8* _pName;
        };

        /** @brief GL 이름공간입니다. GL 은 set 을 버리고 binding 만 보므로 종류별로 번호 공간이 갈립니다. 이름공간은 줄의 주소로 가린다(`RegisterClasses` 와 같은 꼴). */
        struct GlNamespaces
        {
            GlNamespaceRow _uniformBuffer{ "UBO" };
            GlNamespaceRow _textureUnit{ "texture unit" };
            GlNamespaceRow _storageBuffer{ "SSBO" };
            GlNamespaceRow _image{ "image unit" };
            GlNamespaceRow _other{ "?" };
        };
        constexpr GlNamespaces kGlNamespaces{};

        struct ShaderBindingValidatorInternal
        {
            static constexpr uint32 kRegisterAlignment = 16; ///< 4 성분 벡터(레지스터 하나)의 정렬

            /** @brief 리소스 종류 하나의 DX 레지스터 종류와 GL 이름공간입니다. */
            struct BindingTypeRow
            {
                const RegisterClassRow* _pRegisterClass;
                const GlNamespaceRow*   _pGlNamespace;
            };

            static constexpr auto kArrBindingTypeRow = EnumArray<ShaderBindingType, BindingTypeRow>::makeKeyed( {
                {    ShaderBindingType::ConstantBuffer,  { &kRegisterClasses._constantBuffer, &kGlNamespaces._uniformBuffer }},
                {           ShaderBindingType::Texture,    { &kRegisterClasses._shaderResource, &kGlNamespaces._textureUnit }},
                {           ShaderBindingType::Sampler,           { &kRegisterClasses._sampler, &kGlNamespaces._textureUnit }},
                {  ShaderBindingType::StructuredBuffer,  { &kRegisterClasses._shaderResource, &kGlNamespaces._storageBuffer }},
                {ShaderBindingType::RwStructuredBuffer, { &kRegisterClasses._unorderedAccess, &kGlNamespaces._storageBuffer }},
                {         ShaderBindingType::RwTexture,         { &kRegisterClasses._unorderedAccess, &kGlNamespaces._image }},
                {           ShaderBindingType::Unknown,                   { &kRegisterClasses._other, &kGlNamespaces._other }},
            } );

            static const RegisterClassRow& getRegisterClassOf( ShaderBindingType type ) { return *kArrBindingTypeRow[type]._pRegisterClass; }
            static const GlNamespaceRow&   getGlNamespaceOf( ShaderBindingType type ) { return *kArrBindingTypeRow[type]._pGlNamespace; }

            static bool isSPIRV( RHIBackend target )
            {
                const ShaderTargetFormatTable::Info* const pInfo = ShaderTargetFormatTable::find( target );
                return pInfo != nullptr && pInfo->_bSPIRV != 0;
            }

            /// @brief 읽기 · 쓰기 구조 버퍼입니다(SPIR-V 는 둘을 StorageBuffer 하나로 보고한다).
            static bool isStorageBufferType( ShaderBindingType type ) { return type == ShaderBindingType::StructuredBuffer || type == ShaderBindingType::RwStructuredBuffer; }

            /// @brief 리소스 하나가 차지하는 칸 수입니다. 배열 크기를 아는 배열은 원소마다 한 칸이고, 크기를 모르거나 배열이 아니면 한 칸이다.
            static uint32 getSlotCount( const ShaderReflectionData::ReflectedBinding& reflected )
            {
                const bool bKnownArray = reflected._bindCount != kUnknownCount && reflected._bindCount > 1;
                return bKnownArray ? reflected._bindCount : 1u;
            }

            /**
             * @brief 엔진 상수 버퍼 @p buffer 의 필드 이름을 C++ 가 그 버퍼의 값으로 채우는지 반환합니다. `kArrEngineConstant` 의 이름 가운데 `EngineConstantInfo::getBuffer` 가 @p buffer 인 것과,
             *        바인더가 레지스트리 번호로 채우는 bindless 번호 칸(`shaderslot::BindlessIndexField::tryParse`)이 그렇다. 번호는 패스가 등록하므로 번호 칸은 PassCB 에만 둔다.
             */
            static bool isEngineBufferField( string_view name, EngineConstantBuffer buffer )
            {
                for ( const EngineConstant constant : EnumRange<EngineConstant>{} )
                {
                    if ( name == shaderslot::kArrEngineConstant[constant]._pName )
                        return EngineConstantInfo::getBuffer( constant ) == buffer;
                }
                shaderslot::BindlessIndexField indexField{};
                return buffer == EngineConstantBuffer::Pass && shaderslot::BindlessIndexField::tryParse( name, indexField );
            }

            /**
             * @brief 종류가 계약과 "같다" 고 볼 수 있는지 반환합니다.
             * @details SPIR-V 는 읽기/쓰기 구조버퍼를 모두 StorageBuffer 로만 보고하고, 결합 이미지 샘플러는
             *          텍스처와 샘플러를 하나로 보고합니다. 그 차이는 어긋남이 아닙니다.
             */
            static bool matchesType( ShaderBindingType expected, ShaderBindingType actual, RHIBackend target )
            {
                if ( expected == actual )
                    return true;
                if ( isSPIRV( target ) )
                {
                    if ( isStorageBufferType( expected ) && isStorageBufferType( actual ) )
                        return true;
                    const bool bExpectedImage = ( expected == ShaderBindingType::Texture || expected == ShaderBindingType::Sampler );
                    const bool bActualImage   = ( actual == ShaderBindingType::Texture || actual == ShaderBindingType::Sampler );
                    if ( bExpectedImage && bActualImage )
                        return true;
                }
                return false;
            }

            /**
             * @brief `[shift, shift + width)` 안에 드는지 반환합니다.
             * @details 부호 없는 뺄셈이라 `binding < shift` 면 아주 큰 값으로 감겨 width 를 넘습니다.
             *          그래서 하한 비교가 따로 필요 없습니다(b 범위의 shift 는 0 이라 `binding >= 0` 은 늘 참이고,
             *          컴파일러가 그것을 경고합니다).
             */
            static bool isInRange( uint32 binding, uint32 shift, uint32 width ) { return ( binding - shift ) < width; }

            /// @brief Vulkan 세트 0 binding 이 어느 레지스터 범위(b/t/u)인지 반환합니다. 범위 밖이면 Other 입니다.
            static const RegisterClassRow& getVulkanRangeClassOf( uint32 binding )
            {
                namespace vk = shaderslot::vk;
                if ( isInRange( binding, vk::kBShift, vk::kRangeSize ) )
                    return kRegisterClasses._constantBuffer;
                if ( isInRange( binding, vk::kTShift, vk::kRangeSize ) )
                    return kRegisterClasses._shaderResource;
                if ( isInRange( binding, vk::kUShift, vk::kRangeSize ) )
                    return kRegisterClasses._unorderedAccess;
                return kRegisterClasses._other;
            }

            /// @brief Vulkan 세트 0 의 레지스터 범위가 이 종류를 받는지 반환합니다(`RegisterClassRow::_vulkanTypeMask`).
            static bool isTypeInVulkanRange( const RegisterClassRow& rangeClass, ShaderBindingType type ) { return ( rangeClass._vulkanTypeMask & makeTypeBit( type ) ) != 0; }

            /// @brief CB 목록에서만 온 줄의 `ShaderReflectionData::ReflectedBinding::_bindCount` 입니다(배열 크기를 모름). 리소스 목록에서 온 줄은 배열 크기(무제한=0)다.
            static constexpr uint32 kUnknownCount = constant::InvalidIndex::kUint32;

            /// @brief CB 목록과 리소스 목록을 (이름, 종류)로 중복 없이 합칩니다. DX 리플렉션은 cbuffer 를 양쪽에 다 넣습니다.
            static void collect( const ShaderReflectionData& reflection, vector<ShaderReflectionData::ReflectedBinding>& outList )
            {
                // 리소스 목록이 바인딩 위치의 1차 출처다(cbuffer 도 여기 들어 있다). CB 목록은 그 다음이다. 리플렉터가
                // CB 쪽 bindPoint 를 못 채우는 경우가 있다(DXIL, move 뒤 이름 비교).
                for ( const ShaderReflectionData::ReflectedBinding& res : reflection._listResource )
                {
                    const ShaderBindingType type = res._type;
                    appendUnique( outList, res._name, type, res._registerSpace, res._bindPoint, res._bindCount );
                }
                for ( const ShaderBufferInfo& cb : reflection._listConstantBuffer )
                {
                    appendUnique( outList, cb._name, ShaderBindingType::ConstantBuffer, cb._registerSpace, cb._bindPoint, kUnknownCount );
                }
            }

            /// @brief 같은 (이름, 종류)가 이미 있으면 넣지 않습니다.
            static void appendUnique( vector<ShaderReflectionData::ReflectedBinding>& outList, const string& name, ShaderBindingType type, uint32 space, uint32 bindPoint, uint32 bindCount )
            {
                for ( const ShaderReflectionData::ReflectedBinding& reflected : outList )
                {
                    if ( reflected._name == name && reflected._type == type )
                        return;
                }
                ShaderReflectionData::ReflectedBinding reflected{};
                reflected._name          = name;
                reflected._type          = type;
                reflected._registerSpace = space;
                reflected._bindPoint     = bindPoint;
                reflected._bindCount     = bindCount;
                outList.push_back( std::move( reflected ) );
            }

            static void report( vector<ShaderBindingValidator>* pOutListIssue, string_view shaderLabel, const string& resource, string&& message, uint32& inoutCount )
            {
                ++inoutCount;
                SW_LOG_ERROR_ID( "ShaderBindingValidator.ContractViolated", "[Binding contract] %# - %#: %#", string( shaderLabel ).c_str(), resource.c_str(), message.c_str() );
                if ( pOutListIssue != nullptr )
                {
                    ShaderBindingValidator issue{};
                    issue._resource = resource;
                    issue._message  = std::move( message );
                    pOutListIssue->push_back( std::move( issue ) );
                }
            }

            static string formatLocation( const utf8* pFormat, uint32 space, uint32 bindPoint )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "%#(%#, %#)", string( pFormat ), space, bindPoint );
                return resultBuilder.toString();
            }
        };

        ShaderBindingValidator::ReservedBinding::Location at( uint32 space, uint32 bind )
        {
            ShaderBindingValidator::ReservedBinding::Location location{};
            location._space     = space;
            location._bind      = bind;
            location._bDeclared = true;
            return location;
        }

        ShaderBindingValidator::ReservedBinding::Location none()
        {
            return ShaderBindingValidator::ReservedBinding::Location{};
        }

        /// @brief 계약 표에 항목 하나를 더합니다.
        void addReserved( vector<ShaderBindingValidator::ReservedBinding>& list, string name, ShaderBindingType type, ShaderBindingValidator::ReservedBinding::Location dx11,
                          ShaderBindingValidator::ReservedBinding::Location dx12, ShaderBindingValidator::ReservedBinding::Location vulkan, ShaderBindingValidator::ReservedBinding::Location opengl )
        {
            ShaderBindingValidator::ReservedBinding entry{};
            entry._name   = std::move( name );
            entry._type   = type;
            entry._dx11   = dx11;
            entry._dx12   = dx12;
            entry._vulkan = vulkan;
            entry._opengl = opengl;
            list.push_back( entry );
        }

        /// @brief 세트 0 의 (shift + reg) 자리입니다. 슬롯 리소스는 DX11 · DX12 · GL 이 (space 0, register) 로 같아 shift 가 0 이고,
        ///        Vulkan 은 b / t / u 범위마다 시프트(`shaderslot::vk::kBShift` 등)를 더합니다.
        ShaderBindingValidator::ReservedBinding::Location slotAt( uint32 shift, uint32 reg )
        {
            return at( 0, shift + reg );
        }

        /// @brief 슬롯 리소스(b# · t# · u# 버퍼) 하나를 더합니다. DX11 · DX12 는 (space 0, @p reg), Vulkan 은 종류의 범위 시프트를 더한 세트 0 binding,
        ///        GL 은 u# 만 SSBO `SW_GL_UAV_BINDING0 + #` 이고 나머지는 @p reg 그대로입니다.
        void addSlot( vector<ShaderBindingValidator::ReservedBinding>& list, string name, ShaderBindingType type, uint32 reg )
        {
            using Internal         = ShaderBindingValidatorInternal;
            const uint32 vkShift   = Internal::getRegisterClassOf( type )._vulkanShift;
            const uint32 glBinding = type == ShaderBindingType::RwStructuredBuffer ? shaderslot::gl::kUAVBinding0 + reg : reg;
            addReserved( list, std::move( name ), type, slotAt( 0, reg ), slotAt( 0, reg ), slotAt( vkShift, reg ), slotAt( 0, glBinding ) );
        }

        /// @brief 계약 표를 짓습니다. 값은 모두 shaderslot 에서 옵니다. 백엔드가 선언하지 않는 자리는 none() 입니다. 줄마다 리소스 하나인 등록 목록이라 나누지 않는다.
        vector<ShaderBindingValidator::ReservedBinding> makeReservedBindings()
        {
            vector<ShaderBindingValidator::ReservedBinding> list;
            // 상수버퍼: b0 PassCB · b3 ViewCB · b4 FrameCB · b1 MaterialCB · 컴퓨트 b0
            addSlot( list, shaderslot::cbname::kPass, ShaderBindingType::ConstantBuffer, shaderslot::kPassConstantBuffer );
            addSlot( list, shaderslot::cbname::kView, ShaderBindingType::ConstantBuffer, shaderslot::kViewConstantBuffer );
            addSlot( list, shaderslot::cbname::kFrame, ShaderBindingType::ConstantBuffer, shaderslot::kFrameConstantBuffer );
            addSlot( list, shaderslot::cbname::kMaterial, ShaderBindingType::ConstantBuffer, shaderslot::kMaterialConstantBuffer );
            addSlot( list, shaderslot::cbname::kCull, ShaderBindingType::ConstantBuffer, shaderslot::kComputeConstantBuffer );
            addSlot( list, shaderslot::cbname::kSort, ShaderBindingType::ConstantBuffer, shaderslot::kComputeConstantBuffer );
            addSlot( list, shaderslot::cbname::kAnimation, ShaderBindingType::ConstantBuffer, shaderslot::kComputeConstantBuffer );
            // 루트/푸시 상수 블록: DX12 b0 space2, DX11 · GL b2 에뮬. Vulkan 은 푸시 상수라 바인딩 자리가 없다(리플렉션에 안 나온다).
            addReserved( list, shaderslot::cbname::kRootConstants, ShaderBindingType::ConstantBuffer,
                         slotAt( 0, shaderslot::kRootConstantEmulationSlot ), at( shaderslot::kRootConstantSpace, shaderslot::kRootConstantRegister ), none(), slotAt( 0, shaderslot::kRootConstantEmulationSlot ) );
            // 엔진 구조 버퍼(네 백엔드 공통): 이름과 칸은 목록 engine_structured_buffers.hlsli 의 줄이다. 그림자 타일 · 데칼 · 지역 안개처럼 패스 전용 칸 t11 을 나눠 쓰는 버퍼도 든다.
            for ( const EngineStructuredBuffer buffer : EnumRange<EngineStructuredBuffer>{} )
            {
                addSlot( list, shaderslot::kArrEngineStructuredBufferName[buffer], ShaderBindingType::StructuredBuffer, shaderslot::kArrEngineStructuredBufferSlot[buffer] );
            }
            // 패스 전용 버퍼 t11 (네 백엔드 공통): 캔버스 사각형(canvas.hlsl) · 입자(particle.hlsl). 정점 · 픽셀 셰이더가 (루트 상수의 시작 + SV_InstanceID) 번째를 읽는다.
            addSlot( list, shaderslot::resname::kCanvasQuads, ShaderBindingType::StructuredBuffer, shaderslot::kPassBuffer );
            addSlot( list, shaderslot::resname::kParticles, ShaderBindingType::StructuredBuffer, shaderslot::kPassBuffer );
            // 입자 순서 목록 t3 (네 백엔드 공통 — 비어 있던 t0..t3 의 칸): 입자 정점 셰이더가 (루트 상수의 구간 + SV_InstanceID) 번째 칸에서 입자 번호를 읽는다.
            addSlot( list, shaderslot::resname::kParticleOrder, ShaderBindingType::StructuredBuffer, shaderslot::kParticleOrderBuffer );
            // light_grid 컴퓨트: 라이트 t0 · 뷰 정보 t1 읽기, 그리드 u0 쓰기.
            addSlot( list, LightGridShader{}._lights._pName, ShaderBindingType::StructuredBuffer, 0 );
            addSlot( list, LightGridShader{}._views._pName, ShaderBindingType::StructuredBuffer, 1 );
            addSlot( list, LightGridShader{}._grid._pName, ShaderBindingType::RwStructuredBuffer, 0 );
            // gpu_cull 컴퓨트: t0/t1 읽기, u0..u2 쓰기.
            addSlot( list, GPUCullShader{}._instances._pName, ShaderBindingType::StructuredBuffer, 0 );
            addSlot( list, GPUCullShader{}._batchInfo._pName, ShaderBindingType::StructuredBuffer, 1 );
            addSlot( list, GPUCullShader{}._indirectArgs._pName, ShaderBindingType::RwStructuredBuffer, 0 );
            addSlot( list, GPUCullShader{}._visibleInstanceIDs._pName, ShaderBindingType::RwStructuredBuffer, 1 );
            addSlot( list, GPUCullShader{}._lodState._pName, ShaderBindingType::RwStructuredBuffer, 2 );
            // instance_animation 컴퓨트: 인스턴스 버퍼를 u0 으로 고쳐 쓴다.
            addSlot( list, InstanceAnimationShader{}._instances._pName, ShaderBindingType::RwStructuredBuffer, 0 );
            // 엔진 텍스처 칸 t32.. / 머티리얼 텍스처 t16..t31: 에뮬 백엔드(DX11 · GL)만. Vulkan · DX12 는 선언 자체가 없어야 한다.
            // 엔진 텍스처 칸의 GL binding 은 레지스터 번호 그대로다(머티리얼 칸과 같다). 짝 샘플러는 계약에 없다 —
            // DX11 은 정적 세트로 읽고, GL 은 결합 샘플러라 리플렉션에 샘플러 이름이 따로 나오지 않는다(binding.hlsli).
            for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
            {
                const uint32 reg = RHITextureParameter( role ).getEmulatedRegister();
                addReserved( list, string( shaderslot::emulated::kArrEngineTextureSlotName[role] ), ShaderBindingType::Texture, slotAt( 0, reg ), none(), none(), slotAt( 0, reg ) );
            }
            for ( const MaterialTextureSlot slot : EnumRange<MaterialTextureSlot>{} )
            {
                const uint32 reg = RHITextureParameter::makeMaterialSlot( static_cast<uint32>( slot ) ).getEmulatedRegister();
                // 짝 샘플러 이름은 계약에 없다 — 셰이더가 머티리얼 칸을 짝 샘플러 없이 선언하고(binding.hlsli `SW_DECLARE_TEXTURE2D`),
                // DX11 은 정적 세트의 머티리얼 샘플러로, GL 은 유닛에 건 머티리얼 샘플러 객체로 읽는다(`OpenGLRHIDevice::initializeInternal`).
                addReserved( list, string( shaderslot::emulated::kMaterialTextureNames[slot] ), ShaderBindingType::Texture, slotAt( 0, reg ), none(), none(), slotAt( 0, reg ) );
            }
            // 컴퓨트 RW 텍스처 슬롯 u4..u6: 에뮬 백엔드만. GL 은 이미지 유닛(SSBO 와 다른 이름공간).
            for ( const ComputeRWTextureSlot rwSlot : EnumRange<ComputeRWTextureSlot>{} )
            {
                const uint32 slotIndex = static_cast<uint32>( rwSlot );
                addReserved( list, string( shaderslot::emulated::kRWTextureNames[rwSlot] ), ShaderBindingType::RwTexture, slotAt( 0, shaderslot::kComputeTextureUAV0 + slotIndex ), none(),
                             none(), slotAt( 0, shaderslot::gl::kImageUnit0 + slotIndex ) );
            }
            // 네이티브 bindless 텍스처 배열: DX12 t0 space1 / Vulkan set 1 binding 0. RW 배열은 DX12 u0 space1 / Vulkan set 1 binding 3. 에뮬에는 없다.
            addReserved( list, shaderslot::resname::kBindlessTextures, ShaderBindingType::Texture, none(),
                         at( shaderslot::bindless::kTextureSpace, 0 ), at( shaderslot::bindless::kVkTextureSet, shaderslot::bindless::kVkTextureBinding ), none() );
            addReserved( list, shaderslot::resname::kBindlessRwTextures, ShaderBindingType::RwTexture, none(),
                         at( shaderslot::bindless::kTextureSpace, 0 ), at( shaderslot::bindless::kVkTextureSet, shaderslot::bindless::kVkRwTextureBinding ), none() );
            // 정적 샘플러 세트: DX12 s0..s6 배열 + s7 비교(루트 시그니처 정적 샘플러), Vulkan set 1 binding 1 배열 + binding 2 비교(immutable).
            // DX11 은 같은 세트를 s9..s15 샘플러 상태로 건다(bindStaticSamplers). GL 은 결합 샘플러뿐이라 없다.
            addReserved( list, shaderslot::resname::kSamplers, ShaderBindingType::Sampler, none(),
                         none(), at( shaderslot::bindless::kVkTextureSet, shaderslot::bindless::kVkSamplerBinding ), none() );
            for ( const StaticSampler sampler : EnumRange<StaticSampler>{} )
            {
                const uint32 samplerIndex = static_cast<uint32>( sampler );
                addReserved( list, string( shaderslot::kStaticSamplerNames[sampler] ), ShaderBindingType::Sampler, slotAt( 0, shaderslot::dx11::kStaticSampler0 + samplerIndex ),
                             at( 0, samplerIndex ), none(), none() );
            }
            addReserved( list, shaderslot::resname::kShadowSampler, ShaderBindingType::Sampler, none(),
                         at( 0, shaderslot::kSamplerShadowCmp ), at( shaderslot::bindless::kVkTextureSet, shaderslot::bindless::kVkShadowSamplerBinding ), none() );
            return list;
        }

        /**
         * @brief 검사 규칙들입니다. 규칙마다 위반을 `report` 로 남기고 `_issueCount` 를 셉니다.
         * @details 부르는 순서는 `ShaderBindingValidator::validate` 가 정합니다. 2 · 3) 은 리소스마다 이어 불러 알림이 리소스 순서로 묶입니다.
         */
        struct ShaderBindingRuleChecks
        {
            using Internal = ShaderBindingValidatorInternal;

            vector<ShaderBindingValidator>* _pOutListIssue{ nullptr };
            string_view                     _shaderLabel;
            string_view                     _shaderSource; ///< 셰이더 소스 에셋 경로 — 셰이더마다의 표 줄(루트 상수)을 찾는 열쇠
            RHIBackend                      _targetFormat{};
            uint32                          _issueCount{ 0 };

            void report( const string& resource, string&& message ) { Internal::report( _pOutListIssue, _shaderLabel, resource, std::move( message ), _issueCount ); }

            /** @brief `StringBuilder::appendFormat` 서식으로 글을 지어 보고합니다. 서식이 있는 보고마다 빌더를 따로 적지 않게 한다. */
            template <typename... Args>
            void reportFormat( const string& resource, string_view format, const Args&... args )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( format, args... );
                report( resource, textBuilder.toString() );
            }

            /** @brief 이 형식에서 예약 리소스가 놓일 자리입니다. `validate` 가 `Count` 를 먼저 거절한다. */
            const ShaderBindingValidator::ReservedBinding::Location& getExpectedLocation( const ShaderBindingValidator::ReservedBinding& reserved ) const
            {
                switch ( _targetFormat )
                {
                    case RHIBackend::Vulkan:
                        return reserved._vulkan;
                    case RHIBackend::OpenGL:
                        return reserved._opengl;
                    case RHIBackend::DirectX12:
                        return reserved._dx12;
                    case RHIBackend::DirectX11:
                    case RHIBackend::WebGPU: // 리플렉션이 바인드 그룹 번호를 DX11 레지스터로 되돌린다(`ShaderReflectionData::reflect`)
                    case RHIBackend::Count:
                        break;
                }
                return reserved._dx11;
            }

            /** @brief 1) 예약 리소스: 종류와 위치가 이 백엔드 계약과 같은가. */
            void validateReservedBindings( const vector<ShaderReflectionData::ReflectedBinding>& listReflected )
            {
                const utf8* pLocationFormat = _targetFormat == RHIBackend::Vulkan ? "set/binding" : "space/register";
                for ( const ShaderReflectionData::ReflectedBinding& reflected : listReflected )
                {
                    const ShaderBindingValidator::ReservedBinding* pReserved = VectorUtil::findIf( ShaderBindingValidator::getReservedBindings(), [&]( const ShaderBindingValidator::ReservedBinding& reserved )
                    { return reflected._name == reserved._name; } );
                    if ( pReserved == nullptr )
                    {
                        validateUnnamedReservedLocation( reflected, pLocationFormat );
                        continue;
                    }

                    if ( Internal::matchesType( pReserved->_type, reflected._type, _targetFormat ) == false )
                        reportFormat( reflected._name, "종류가 계약과 다릅니다 — 기대 %#, 리플렉션 %#", EnumNameCache::getEnumName( pReserved->_type ), EnumNameCache::getEnumName( reflected._type ) );

                    const ShaderBindingValidator::ReservedBinding::Location& expected = getExpectedLocation( *pReserved );
                    if ( expected._bDeclared == false )
                    {
                        reportFormat( reflected._name, "이 백엔드 계약에는 없는 예약 리소스가 선언돼 있습니다 (리플렉션 %#)",
                                      Internal::formatLocation( pLocationFormat, reflected._registerSpace, reflected._bindPoint ) );
                        continue;
                    }
                    if ( reflected._bindPoint != expected._bind || reflected._registerSpace != expected._space )
                    {
                        reportFormat( reflected._name, "위치가 계약과 다릅니다 — 기대 %#, 리플렉션 %#", Internal::formatLocation( pLocationFormat, expected._space, expected._bind ),
                                      Internal::formatLocation( pLocationFormat, reflected._registerSpace, reflected._bindPoint ) );
                    }
                }
            }

            /**
             * @brief 예약 이름이 아닌 텍스처 · 샘플러가 예약 텍스처 · 샘플러 자리(엔진 · 머티리얼 칸, 정적 샘플러)를 차지했는지 봅니다.
             * @details 칸 이름은 C++ 표(`kArrEngineTextureSlotName` · `kMaterialTextureNames` · `kStaticSamplerNames`)와 셰이더 선언이 따로 적는다. 한쪽 이름만 바뀌면
             *          그 칸은 예약 검사를 비켜 가므로 자리로 다시 본다. SPIR-V(Vulkan · GL · WebGPU)는 결합 샘플러의 이름 보고가 백엔드마다 달라 보지 않는다 —
             *          Windows 쿠킹은 DX11 · DX12 를 늘 굽기 때문에 어긋남은 거기서 걸린다.
             */
            void validateUnnamedReservedLocation( const ShaderReflectionData::ReflectedBinding& reflected, const utf8* pLocationFormat )
            {
                const bool bTextureOrSampler = reflected._type == ShaderBindingType::Texture || reflected._type == ShaderBindingType::Sampler;
                if ( bTextureOrSampler == false || Internal::isSPIRV( _targetFormat ) )
                    return;
                for ( const ShaderBindingValidator::ReservedBinding& reserved : ShaderBindingValidator::getReservedBindings() )
                {
                    const ShaderBindingValidator::ReservedBinding::Location& expected      = getExpectedLocation( reserved );
                    const bool                                               bSameLocation = reserved._type == reflected._type && expected._bDeclared && expected._bind == reflected._bindPoint && expected._space == reflected._registerSpace;
                    if ( bSameLocation == false )
                        continue;
                    reportFormat( reflected._name, "예약 자리 %# 는 %# 의 자리인데 계약 표에 없는 이름이 차지합니다 (셰이더 선언과 C++ 칸 이름 표가 어긋났다)",
                                  Internal::formatLocation( pLocationFormat, reflected._registerSpace, reflected._bindPoint ), reserved._name );
                    return;
                }
            }

            /**
             * @brief 엔진 상수 버퍼(PassCB · ViewCB · FrameCB)를 읽는 셰이더라면 엔진 표(`shaderslot::kArrEngineConstant` · `EngineConstantInfo::getBuffer`)와 그 버퍼의 필드가 양쪽으로 맞는지 봅니다.
             * @details 표와 binding.hlsli 의 버퍼 몸통은 한 목록(engine_constants.hlsli)에서 나온다. 여기서 걸리는 것은 몸통에 손으로 적은 필드와 제 버퍼를 따로 선언한 셰이더다.
             *          바인더는 버퍼에 없는 이름을 건너뛰고, 아무도 채우지 않는 필드는 0 으로 남는다. 그래서 이 버퍼에 드는 표의 이름이 모두 필드로 있는지와,
             *          필드마다 C++ 가 이 버퍼의 값으로 채우는지(`isEngineBufferField`)를 함께 본다. 다른 버퍼에 들어야 할 칸이 여기 있으면 그 칸은 뷰 · 프레임마다 한 번
             *          (또는 패스마다) 올라가 C++ 가 쓰는 때와 어긋난다. 풀스크린 패스가 덧붙인 칸(PassCB 만)은 표지 `kPassUserParamsBegin` 의 오프셋부터이고
             *          패스 정의가 이름으로 채우므로 둘째 검사에서 뺀다. D3D 리플렉션은 쓰지 않는 필드도 목록에 남겨 DX11 · DX12 만 본다(SPIR-V 쪽은
             *          컴파일러가 버린 필드가 빠질 수 있다). 멤버 목록이 빈 버퍼(리소스 목록에서만 온 것)는 건너뛴다.
             */
            void validateEngineConstants( const ShaderReflectionData& reflection )
            {
                if ( Internal::isSPIRV( _targetFormat ) )
                    return;
                for ( const ShaderBufferInfo& buffer : reflection._listConstantBuffer )
                {
                    EngineConstantBuffer engineBuffer{};
                    if ( buffer._listVariable.empty() || shaderslot::ShaderFieldNameUtil::tryGetEngineConstantBuffer( string_view( buffer._name ), engineBuffer ) == false )
                        continue;
                    for ( const EngineConstant constant : EnumRange<EngineConstant>{} )
                    {
                        if ( EngineConstantInfo::getBuffer( constant ) != engineBuffer )
                            continue;
                        const string_view name( shaderslot::kArrEngineConstant[constant]._pName );
                        const bool        bFound = ContainerUtil::containsIf( buffer._listVariable, [&]( const ShaderVariableInfo& variable )
                        { return string_view( variable._name ) == name; } );
                        if ( bFound )
                            continue;
                        reportFormat( buffer._name, "%# 에 엔진 상수 필드 %# 가 없습니다 (버퍼 몸통은 engine_constants.hlsli 의 그 버퍼 목록으로만 편다 — binding.hlsli 1 절)", buffer._name,
                                      shaderslot::kArrEngineConstant[constant]._pName );
                    }

                    uint32 userParamsOffset = constant::InvalidIndex::kUint32;
                    for ( const ShaderVariableInfo& variable : buffer._listVariable )
                    {
                        if ( engineBuffer == EngineConstantBuffer::Pass && string_view( variable._name ) == shaderslot::kPassUserParamsBegin )
                            userParamsOffset = variable._offset;
                    }
                    for ( const ShaderVariableInfo& variable : buffer._listVariable )
                    {
                        if ( variable._offset >= userParamsOffset || Internal::isEngineBufferField( string_view( variable._name ), engineBuffer ) )
                            continue;
                        reportFormat( buffer._name,
                                      "%# 필드 %# 를 C++ 가 이 버퍼의 값으로 채우지 않습니다 (engine_constants.hlsli 의 이 버퍼 목록에 한 줄로 더하거나, "
                                      "풀스크린 패스 칸이면 SW_PASS_CB_USER_PARAMS 에 둔다)",
                                      buffer._name, variable._name );
                    }
                }
            }

            /** @brief DX12 space0 슬롯 하나가 루트 시그니처의 슬롯 수 안인지 봅니다. */
            void validateDx12SlotLimit( const ShaderReflectionData::ReflectedBinding& reflected )
            {
                const RegisterClassRow& registerClass = Internal::getRegisterClassOf( reflected._type );
                const uint32            limit         = registerClass._dx12SlotLimit;
                if ( limit > 0 && reflected._bindPoint >= limit )
                    reportFormat( reflected._name, "%#%# 은 루트 시그니처의 슬롯 수(%#)를 넘습니다", string( registerClass._pLetter ), reflected._bindPoint, limit );
            }

            /** @brief 3) DX12: space0 = 슬롯(CB 는 루트 CBV, t · u 는 디스크립터 테이블, 그리고 정적 샘플러), space1 = 텍스처 배열(t0, 무제한), space2 = 루트 상수(b0). 그 밖은 루트 시그니처에 없다. */
            void validateDx12Space( const ShaderReflectionData::ReflectedBinding& reflected )
            {
                namespace bindless = shaderslot::bindless;
                if ( reflected._registerSpace == 0 )
                {
                    validateDx12SlotLimit( reflected );
                }
                else if ( reflected._registerSpace == bindless::kTextureSpace )
                {
                    const bool bTypeOk                     = ( reflected._type == ShaderBindingType::Texture || reflected._type == ShaderBindingType::RwTexture );
                    const bool bViolatesUnboundedArrayRule = bTypeOk == false || reflected._bindPoint != 0 || ( reflected._bindCount != Internal::kUnknownCount && reflected._bindCount != 0 );
                    if ( bViolatesUnboundedArrayRule )
                        report( reflected._name, "space1 은 무제한 텍스처 배열(t0 / u0, []) 전용입니다" );
                }
                else if ( reflected._registerSpace == shaderslot::kRootConstantSpace )
                {
                    if ( reflected._type != ShaderBindingType::ConstantBuffer || reflected._bindPoint != shaderslot::kRootConstantRegister )
                        report( reflected._name, "space2 는 루트 상수(b0) 전용입니다" );
                }
                else
                {
                    reportFormat( reflected._name, "루트 시그니처에 없는 register space %# 을 참조합니다", reflected._registerSpace );
                }
            }

            /** @brief 3) Vulkan: 세트 0 은 종류별 시프트 범위, 세트 1 은 텍스처 배열 · 샘플러 · RW 텍스처 배열 전용이다. 그 밖의 세트는 파이프라인 레이아웃에 없다. */
            void validateVulkanSet( const ShaderReflectionData::ReflectedBinding& reflected )
            {
                namespace bindless = shaderslot::bindless;
                namespace vk       = shaderslot::vk;
                if ( reflected._registerSpace == 0 )
                {
                    const RegisterClassRow& rangeClass = Internal::getVulkanRangeClassOf( reflected._bindPoint );
                    if ( &rangeClass == &kRegisterClasses._other )
                        reportFormat( reflected._name, "세트 0 의 슬롯 범위 밖 binding %# 입니다 (b 0.., t %#.., u %#..)", reflected._bindPoint, vk::kTShift, vk::kUShift );
                    else if ( Internal::isTypeInVulkanRange( rangeClass, reflected._type ) == false )
                        reportFormat( reflected._name, "binding %# 은 %# 범위인데 리소스 종류가 %# 입니다", reflected._bindPoint, rangeClass._pLetter, EnumNameCache::getEnumName( reflected._type ) );
                }
                else if ( reflected._registerSpace == bindless::kVkTextureSet )
                {
                    const bool bArray                  = ( reflected._bindPoint == bindless::kVkTextureBinding ) && ( reflected._type == ShaderBindingType::Texture || reflected._type == ShaderBindingType::Sampler );
                    const bool bSampler                = ( reflected._bindPoint == bindless::kVkSamplerBinding || reflected._bindPoint == bindless::kVkShadowSamplerBinding ) && reflected._type == ShaderBindingType::Sampler;
                    const bool bRwArray                = ( reflected._bindPoint == bindless::kVkRwTextureBinding ) && reflected._type == ShaderBindingType::RwTexture;
                    const bool bUnknownBindlessBinding = bArray == false && bSampler == false && bRwArray == false;
                    if ( bUnknownBindlessBinding )
                        report( reflected._name, "세트 1 은 텍스처 배열(binding 0)·샘플러(binding 1·2)·RW 텍스처 배열(binding 3) 전용입니다" );
                }
                else
                {
                    reportFormat( reflected._name, "파이프라인 레이아웃에 없는 descriptor set %# 을 참조합니다 (세트는 0·1)", reflected._registerSpace );
                }
            }

            /** @brief 2) 리소스 @p indexA 가 뒤의 리소스와 같은 자리를 차지하는지 봅니다(백엔드마다 이름공간이 다르다). */
            void validateCollisionsAfter( const vector<ShaderReflectionData::ReflectedBinding>& listReflected, size_t indexA )
            {
                const ShaderReflectionData::ReflectedBinding& reflectedA = listReflected[indexA];
                for ( size_t indexB = indexA + 1; indexB < listReflected.size(); ++indexB )
                {
                    const ShaderReflectionData::ReflectedBinding& reflectedB = listReflected[indexB];
                    if ( reflectedA._bindPoint != reflectedB._bindPoint )
                        continue;

                    bool   bCollide{ false };
                    string where;
                    if ( _targetFormat == RHIBackend::Vulkan )
                    {
                        bCollide = ( reflectedA._registerSpace == reflectedB._registerSpace );
                        where    = Internal::formatLocation( "set/binding", reflectedA._registerSpace, reflectedA._bindPoint );
                    }
                    else if ( _targetFormat == RHIBackend::OpenGL )
                    {
                        const GlNamespaceRow& nsA = Internal::getGlNamespaceOf( reflectedA._type );
                        bCollide                  = ( &nsA != &kGlNamespaces._other && &nsA == &Internal::getGlNamespaceOf( reflectedB._type ) );
                        StringBuilder<constant::buffer::kMax256> whereBuilder;
                        whereBuilder.appendFormat( "%# binding %#", string( nsA._pName ), reflectedA._bindPoint );
                        where = whereBuilder.toString();
                    }
                    else
                    {
                        const RegisterClassRow& registerClassA = Internal::getRegisterClassOf( reflectedA._type );
                        bCollide                               = ( reflectedA._registerSpace == reflectedB._registerSpace && &registerClassA != &kRegisterClasses._other && &registerClassA == &Internal::getRegisterClassOf( reflectedB._type ) );
                        StringBuilder<constant::buffer::kMax256> whereBuilder;
                        whereBuilder.appendFormat( "%#%# space%#", string( registerClassA._pLetter ), reflectedA._bindPoint, reflectedA._registerSpace );
                        where = whereBuilder.toString();
                    }
                    if ( bCollide )
                        reportFormat( reflectedA._name, "'%#' 와 같은 자리를 차지합니다 (%#)", reflectedB._name, where );
                }
            }

            /** @brief 2 · 3) 리소스마다 백엔드 자리 규칙(DX12 space / Vulkan set · 범위 / GL set 0)을 보고 뒤 리소스와의 충돌을 봅니다. */
            void validateSlotRulesAndCollisions( const vector<ShaderReflectionData::ReflectedBinding>& listReflected )
            {
                for ( size_t indexA = 0; indexA < listReflected.size(); ++indexA )
                {
                    const ShaderReflectionData::ReflectedBinding& reflectedA = listReflected[indexA];
                    if ( _targetFormat == RHIBackend::DirectX12 && reflectedA._type != ShaderBindingType::Unknown )
                        validateDx12Space( reflectedA );
                    if ( _targetFormat == RHIBackend::Vulkan && reflectedA._type != ShaderBindingType::Unknown )
                        validateVulkanSet( reflectedA );
                    if ( _targetFormat == RHIBackend::OpenGL && reflectedA._registerSpace != 0 )
                        reportFormat( reflectedA._name, "OpenGL 은 descriptor set 을 무시하는데 set %# 로 선언돼 있습니다 — binding %# 하나로 취급됩니다", reflectedA._registerSpace, reflectedA._bindPoint );
                    validateMessageSlot( reflectedA );
                    validateCollisionsAfter( listReflected, indexA );
                }
            }

            /**
             * @brief 쓰기 슬롯 u7 은 셰이더 메시지 링(g_GPUMessageRW) 전용이고, 그 링은 u7 에만 놓인다(컴퓨트 · 그래픽스 단계 모두. DX11 은 렌더 타깃 뒤의 u8 도 링의 자리다). RW 텍스처 자리 u4..u6 에는 버퍼가 놓이지 않는다.
             * @details SPIR-V 는 RW 구조버퍼도 StorageBuffer(읽기 구조버퍼와 같은 종류)로 보고하므로 종류로 거르면 Vulkan · GL 에서 이 검사가 돌지 않는다 — 스토리지 버퍼는 모두 본다.
             */
            void validateMessageSlot( const ShaderReflectionData::ReflectedBinding& reflected )
            {
                // SPIR-V 의 StorageBuffer 는 읽기 · 쓰기를 모른다(Vulkan · GL) — 다만 WebGPU 리플렉션은 띠로 정확히 가른 이름을 준다(`reflectWebGPU`).
                const bool bAmbiguousStorage = Internal::isSPIRV( _targetFormat ) && _targetFormat != RHIBackend::WebGPU;
                const bool bWritableType     = &Internal::getRegisterClassOf( reflected._type ) == &kRegisterClasses._unorderedAccess ||
                                               ( bAmbiguousStorage && reflected._type == ShaderBindingType::StructuredBuffer );
                if ( reflected._registerSpace != 0 || bWritableType == false )
                    return;
                const uint32 bindOffset   = _targetFormat == RHIBackend::Vulkan ? shaderslot::vk::kUShift : ( _targetFormat == RHIBackend::OpenGL ? shaderslot::gl::kUAVBinding0 : 0u );
                const bool   bMessageName = reflected._name == shaderslot::resname::kGPUMessageRing;
                const bool   bMessageSlot = reflected._bindPoint == bindOffset + shaderslot::kGPUMessageUAV ||
                                            ( _targetFormat == RHIBackend::DirectX11 && reflected._bindPoint == shaderslot::kGPUMessageUAVBehindTargets );
                if ( bMessageName != bMessageSlot )
                {
                    report( reflected._name, "쓰기 슬롯 u7 은 셰이더 메시지 링(g_GPUMessageRW) 전용이고 그 링은 u7 에만 놓입니다(DX11 은 u8 도 링의 자리입니다)" );
                    return;
                }
                const bool bInUAVBand = bindOffset <= reflected._bindPoint && reflected._bindPoint < bindOffset + shaderslot::kComputeUAVSlotCount; // SPIR-V 의 읽기 버퍼는 띠 밖이다
                const bool bBufferUAV = bInUAVBand && reflected._type != ShaderBindingType::RwTexture;
                if ( bBufferUAV && shaderslot::UAVSlotUtil::isBufferSlot( reflected._bindPoint - bindOffset ) == false )
                    report( reflected._name, "쓰기 슬롯 u4..u6 은 RW 텍스처 자리입니다 — 버퍼는 u0..u3 에 둡니다" );
            }

            /**
             * @brief 4) 구조체 버퍼 원소: 엔진이 모든 백엔드에 같은 바이트(DX 의 촘촘한 배치, `-fvk-use-dx-layout`)를 올리므로 그 배치가 GL 의 std430 과도 같아야 한다.
             * @details GL 은 SPIR-V 를 그대로 받는데(ARB_gl_spirv) 규격이 Offset · ArrayStride 가 std430 을 지키라고 한다 — 어긋나면 드라이버마다 다르게 읽는다(NVIDIA 는
             *          std430 으로 읽어 52 바이트 머티리얼 원소를 64 간격으로 읽었다, AMD 는 SPIR-V 값을 따라 숨어 있었다). 그래서 백엔드와 상관없이 같은 규칙으로 막는다:
             *          2 성분 벡터는 8, 3 · 4 성분 벡터와 행렬은 16 바이트 경계에서 시작하고, 원소 크기는 가장 큰 정렬의 배수여야 한다. 언리얼은 셰이더 매개변수 구조체를 같은 규칙(16 바이트 행)으로 맞춘다.
             */
            void validateStructuredElementLayouts( const ShaderReflectionData& reflection )
            {
                for ( const ShaderBufferInfo& element : reflection._listStructuredElement )
                {
                    uint32 structAlign = 4;
                    for ( const ShaderVariableInfo& variable : element._listVariable )
                    {
                        const uint32 align = computeStd430Alignment( variable );
                        structAlign        = MathUtil::max( structAlign, align );
                        if ( variable._offset % align != 0 )
                        {
                            reportFormat( element._name, "원소의 '%#'(%#)가 오프셋 %# 에서 시작합니다 — GL std430 은 %# 바이트 경계를 요구한다(멤버 순서를 바꾸거나 채움을 넣을 것)", variable._name,
                                          variable.describeType(), variable._offset, align );
                        }
                    }
                    if ( element._totalSize % structAlign != 0 )
                        reportFormat( element._name, "원소 크기 %# 가 %# 의 배수가 아닙니다 — GL std430 의 배열 간격과 DX 의 원소 간격이 달라진다(끝에 채움을 넣을 것)", element._totalSize, structAlign );
                }
            }

            /**
             * @brief 4-1) 셰이더 구조체(구조 버퍼 원소 · 상수 버퍼)가 C++ 크기 표(`shaderslot::kArrGPUStructSize`)의 줄과 같은 크기인가. 표에 없는 구조체는 DX 에서 위반이다.
             * @details 실행 중 stride 대조(개발 구성, `IShaderResourceSink::onShaderElementSize` 를 받는 쪽)는 검증 개발 기능이 붙은 실행에서 그 패스가 돌 때만 걸린다. 쿠킹에서 막아 셰이더만 고친 경우도 잡는다.
             *          원소 크기는 모든 형식에서 본다(`-fvk-use-dx-layout` 이라 바이트가 같다). 상수 버퍼와 표에 없는 이름은 DX11 · DX12 만 본다 — SPIR-V 는 블록 크기를
             *          16 바이트로 올리지 않고, Windows 쿠킹은 DX 를 늘 굽는다. 기본형 원소(`StructuredBuffer<uint>` — DX 는 멤버 `$Element` 하나로 낸다)는 묻지 않는다.
             */
            void validateGPUStructSizes( const ShaderReflectionData& reflection )
            {
                const bool bDx = Internal::isSPIRV( _targetFormat ) == false;
                for ( const ShaderBufferInfo& element : reflection._listStructuredElement )
                {
                    const bool bScalarElement = element._listVariable.size() == 1 && element._listVariable[0]._name == "$Element";
                    if ( bScalarElement == false )
                        validateGPUStructSize( element, "원소", bDx );
                }
                if ( bDx == false )
                    return;
                for ( const ShaderBufferInfo& buffer : reflection._listConstantBuffer )
                {
                    EngineConstantBuffer engineBuffer{};
                    if ( buffer._name == shaderslot::cbname::kRootConstants )
                        validateRootConstantSize( reflection );
                    else if ( shaderslot::ShaderFieldNameUtil::tryGetEngineConstantBuffer( buffer._name, engineBuffer ) == false ) // 엔진 상수 버퍼는 필드 이름으로 대조한다(validateEngineConstants)
                        validateGPUStructSize( buffer, "상수 버퍼", true );
                }
            }

            /**
             * @brief 루트 상수 블록의 크기가 이 셰이더의 표 줄(`shaderslot::kArrGPUStructSize` 의 (셰이더, SwRootConstants))과 같은가. 줄은 공유 구조체(root_constant_blocks.hlsli)의 sizeof 거나, 숫자면 C++ 형식이 static_assert 로 본다.
             * @details 블록은 셰이더마다 내용이 달라 셰이더 경로로 줄을 찾는다. 줄이 없는 셰이더(데이터로 블록을 정하는 패스 · 머티리얼 셰이더)는 개발 구성의 드로우별 검사
             *          (`RHIRecordingBindings::RootConstants::consumeForDraw`)가 본다. 크기는 cbuffer 의 16 바이트 올림을 빼고 마지막 멤버의 끝까지다(C++ 가 쓰는 칸 수와 같은 단위).
             */
            void validateRootConstantSize( const ShaderReflectionData& reflection )
            {
                const string                           shader( _shaderSource );
                const shaderslot::GPUStructSize* const pRow = shaderslot::GPUStructSize::find( shader.c_str(), shaderslot::cbname::kRootConstants );
                if ( pRow == nullptr )
                    return;
                const uint32 bytes = reflection.findRootConstantBytes();
                if ( bytes == pRow->_bytes )
                    return;
                reportFormat( string( shaderslot::cbname::kRootConstants ),
                              "루트 상수 %# 바이트가 C++ 크기 표의 %# 바이트와 다릅니다(%# 의 블록을 root_constant_blocks.hlsli 의 구조체로 선언하거나, shaderslot::kArrGPUStructSize 의 숫자 줄과 C++ static_assert 를 함께 고칠 것)", bytes,
                              pRow->_bytes, shader );
            }

            void validateGPUStructSize( const ShaderBufferInfo& buffer, const utf8* pWhat, bool bReportUnknown )
            {
                const shaderslot::GPUStructSize* const pRow = shaderslot::GPUStructSize::find( nullptr, buffer._name.c_str() );
                if ( pRow == nullptr )
                {
                    if ( bReportUnknown == false )
                        return;
                    reportFormat( buffer._name, "%# 가 C++ 크기 표(shaderslot::kArrGPUStructSize)에 없습니다 — C++ 가 이 배치를 모른다(구조체를 두 언어 공유 헤더에 선언하고 sizeof 줄을 더할 것)", string( pWhat ) );
                    return;
                }
                if ( pRow->_bytes == shaderslot::GPUStructSize::kLayoutFromReflection || buffer._totalSize == pRow->_bytes )
                    return;
                reportFormat( buffer._name, "%# 크기 %# 가 C++ 형식의 %# 바이트와 다릅니다(shaderslot::kArrGPUStructSize — 공유 선언이면 상수 버퍼 16 바이트 칸 · std430 배치 차이를 볼 것)", string( pWhat ), buffer._totalSize, pRow->_bytes );
            }

            /** @brief 멤버 꼴(스칼라 · 벡터 · 행렬)의 std430 기본 정렬입니다. */
            static uint32 computeStd430Alignment( const ShaderVariableInfo& variable )
            {
                if ( variable.isMatrix() )
                    return ShaderBindingValidatorInternal::kRegisterAlignment; // 열 하나가 4 성분 벡터 정렬
                if ( variable._columns == 2 )
                    return 8;
                if ( variable._columns >= 3 )
                    return ShaderBindingValidatorInternal::kRegisterAlignment;
                return 4;
            }

            /**
             * @brief 6) 단계 하나가 쓰는 텍스처 단위 수가 백엔드 한도(`Config/Build/CookContract.json` 의 stage_texture_unit_limit) 안인가.
             * @details 단위는 텍스처 바인딩 자리 하나다 — GL 은 결합 샘플러라 같은 binding 의 텍스처 · 샘플러가 한 단위이고, 배열은 원소마다 한 단위다.
             *          넘어도 DXC 는 컴파일하고 드라이버마다 결과가 갈린다(Mesa 는 링크 실패, NVIDIA 는 통과) — 그래서 쿠킹이 모든 드라이버의 한도로 멈춘다.
             */
            void validateStageTextureUnitLimit( const vector<ShaderReflectionData::ReflectedBinding>& listReflected )
            {
                const optional<uint32> limit = ShaderBindingValidator::findStageTextureUnitLimit( _targetFormat );
                if ( limit.has_value() == false )
                    return;
                const bool     bCombined = _targetFormat == RHIBackend::OpenGL; // WebGPU 도 SPIR-V 를 거치지만 WGSL 은 샘플러를 따로 센다
                vector<uint32> listUnit;
                for ( const ShaderReflectionData::ReflectedBinding& reflected : listReflected )
                {
                    const bool bTextureUnit = reflected._type == ShaderBindingType::Texture || ( bCombined && reflected._type == ShaderBindingType::Sampler );
                    if ( bTextureUnit == false )
                        continue;
                    const uint32 count = Internal::getSlotCount( reflected );
                    for ( uint32 element = 0; element < count; ++element )
                    {
                        const uint32 unit = reflected._bindPoint + element;
                        VectorUtil::addUnique( listUnit, unit );
                    }
                }
                if ( listUnit.size() <= *limit )
                    return;
                reportFormat( "", "단계 하나가 텍스처 단위 %# 개를 씁니다 — 이 백엔드의 단계 한도 %# 를 넘습니다(Config/Build/CookContract.json stage_texture_unit_limit). 런타임 인덱스로 칸을 고르는 읽기를 역할 칸(SW_ENGINE_ROLE)으로 바꿀 것",
                              static_cast<uint32>( listUnit.size() ), *limit );
            }

            /**
             * @brief 7) 단계 하나가 쓰는 저장 버퍼(읽기 · 쓰기 구조 버퍼, 바이트 주소 버퍼) 수가 형식 한도(`Config/Build/CookContract.json` 의 stage_storage_buffer_limit) 안인가.
             * @details WebGPU 는 read-only storage 도 maxStorageBuffersPerShaderStage 로 센다. 장치가 어댑터에 그 값을 요구하므로, 넘는 바이너리는 기본 한도만 주는 기기에서 파이프라인을 못 만든다.
             */
            void validateStageStorageBufferLimit( const vector<ShaderReflectionData::ReflectedBinding>& listReflected )
            {
                const optional<uint32> limit = ShaderBindingValidator::findStageStorageBufferLimit( _targetFormat );
                if ( limit.has_value() == false )
                    return;
                uint32 count = 0;
                for ( const ShaderReflectionData::ReflectedBinding& reflected : listReflected )
                {
                    if ( Internal::isStorageBufferType( reflected._type ) == false )
                        continue;
                    count += Internal::getSlotCount( reflected );
                }
                if ( count <= *limit )
                    return;
                reportFormat( "", "단계 하나가 저장 버퍼 %# 개를 씁니다 — 이 백엔드의 단계 한도 %# 를 넘습니다(Config/Build/CookContract.json stage_storage_buffer_limit). 버퍼를 합치거나(구조 버퍼 하나에 구간) 패스를 나눌 것",
                              count, *limit );
            }

            /**
             * @brief 5) 정점 입력: 시맨틱이 정점 레이아웃 표(constant::render::MeshVertexTable::getAttributes)에 있고, Vulkan · GL 은 location 까지 같은가.
             * @details DX 는 시맨틱 이름으로 묶어 순서가 달라도 맞지만, 두 백엔드는 선언 순서가 location 이라 중간 속성을
             *          빼먹으면 그 뒤가 한 칸씩 당겨진다(색을 읽으려다 노멀을 읽는다). 픽셀로는 늦게 드러난다.
             */
            void validateVertexInputs( const ShaderReflectionData& reflection )
            {
                for ( const ShaderReflectionData::VertexInputInfo& input : reflection._listVertexInput )
                {
                    const RHIVertexAttribute*               pAttribute = VectorUtil::findIf( constant::render::arrPackedMeshVertexAttribute, [&]( const RHIVertexAttribute& attribute ) // 두 형식 표의 시맨틱 · location 은 같다
                    { return input._semantic == attribute._pSemanticName; } );
                    StringBuilder<constant::buffer::kMax64> labelBuilder;
                    labelBuilder.appendFormat( "%#%#", input._semantic, input._semanticIndex );
                    const string label = labelBuilder.toString();
                    if ( pAttribute == nullptr || input._semanticIndex != 0 )
                    {
                        report( label, "정점 레이아웃 표(constant::render::MeshVertexTable::getAttributes)에 없는 정점 입력입니다 — 정점을 받는 셰이더는 VertexInput 을 쓸 것" );
                        continue;
                    }
                    const bool bLocationByDeclaration = _targetFormat == RHIBackend::Vulkan || _targetFormat == RHIBackend::OpenGL;
                    if ( bLocationByDeclaration && input._location != pAttribute->_location )
                        reportFormat( label, "location 이 정점 레이아웃 표와 다릅니다 — 기대 %#, 리플렉션 %# (Vulkan·GL 은 선언 순서로 location 을 매긴다 — VertexInput 을 쓸 것)", pAttribute->_location, input._location );
                }
            }
        };
    } // namespace

    const vector<ShaderBindingValidator::ReservedBinding>& ShaderBindingValidator::getReservedBindings()
    {
        static const vector<ReservedBinding> s_list = makeReservedBindings();
        return s_list;
    }

    uint32 ShaderBindingValidator::validate( const ShaderReflectionData& reflection, RHIBackend targetFormat, string_view shaderSource, string_view shaderLabel,
                                             vector<ShaderBindingValidator>* pOutListIssue )
    {
        vector<ShaderReflectionData::ReflectedBinding> listReflected;
        ShaderBindingValidatorInternal::collect( reflection, listReflected );

        ShaderBindingRuleChecks checks{};
        checks._pOutListIssue = pOutListIssue;
        checks._shaderLabel   = shaderLabel;
        checks._shaderSource  = shaderSource;
        checks._targetFormat  = targetFormat;
        if ( targetFormat == RHIBackend::Count )
        {
            checks.report( "", "알 수 없는 셰이더 형식이라 어느 백엔드 계약으로도 검사하지 않았습니다" );
            return checks._issueCount;
        }
        checks.validateReservedBindings( listReflected );
        checks.validateSlotRulesAndCollisions( listReflected );
        checks.validateVertexInputs( reflection );
        checks.validateStructuredElementLayouts( reflection );
        checks.validateGPUStructSizes( reflection );
        checks.validateEngineConstants( reflection );
        checks.validateStageTextureUnitLimit( listReflected );
        checks.validateStageStorageBufferLimit( listReflected );
        return checks._issueCount;
    }

    optional<uint32> ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend targetFormat )
    {
#define SW_STAGE_TEXTURE_UNIT_LIMIT_ROW( backend, limit ) \
    if ( targetFormat == RHIBackend::backend )            \
        return static_cast<uint32>( limit );
        SW_STAGE_TEXTURE_UNIT_LIMIT_TABLE( SW_STAGE_TEXTURE_UNIT_LIMIT_ROW )
#undef SW_STAGE_TEXTURE_UNIT_LIMIT_ROW
        return nullopt;
    }

    optional<uint32> ShaderBindingValidator::findStageStorageBufferLimit( RHIBackend targetFormat )
    {
#define SW_STAGE_STORAGE_BUFFER_LIMIT_ROW( backend, limit ) \
    if ( targetFormat == RHIBackend::backend )              \
        return static_cast<uint32>( limit );
        SW_STAGE_STORAGE_BUFFER_LIMIT_TABLE( SW_STAGE_STORAGE_BUFFER_LIMIT_ROW )
#undef SW_STAGE_STORAGE_BUFFER_LIMIT_ROW
        return nullopt;
    }
} // namespace sw
