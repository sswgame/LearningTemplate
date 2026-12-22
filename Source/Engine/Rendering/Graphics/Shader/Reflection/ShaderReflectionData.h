/**
 * @file ShaderReflectionData.h
 * @brief 셰이더 바이트코드 리플렉션 데이터입니다.
 */
#pragma once
#include "Core/Base/expected.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/RHIThreadGroupSize.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class RHIBackend : uint32;

    /**
     * @brief 바인딩 하나가 가리키는 리소스 종류입니다. 리플렉터(DX · SPIR-V · WebGPU)가 바로 이 열거로 내고, 바인딩 레이아웃 · 계약 검사가 그대로 읽는다.
     * @details 예전에는 리플렉터가 글자("Texture", "StorageBuffer", "UAV")로 내고 읽는 쪽이 글자를 비교해 다시 분류했다 — 철자 하나가 틀리면 조용히 `Unknown` 이었다.
     */
    ENUM()
    enum class ShaderBindingKind : uint8
    {
        ConstantBuffer,
        Texture,
        Sampler,
        StructuredBuffer,
        RwStructuredBuffer,
        RwTexture,
        Unknown,
        Count
    };

    /**
     * @brief 셰이더 코드가 CB 멤버를 실제로 읽는지입니다(DXC · FXC 리플렉션의 `D3D_SVF_USED`).
     * @details SPIR-V · GLSL 리플렉션과 쿠킹한 매니페스트는 알려 주지 않아 `Unknown` 이다 — 그때 검사(패스 입력 계약 ⊆ 셰이더가 읽는 역할)는 하지 않는다.
     */
    ENUM()
    enum class ShaderVariableUsage : uint8
    {
        Unknown = 0,
        Used,
        Unused,
    };

    /**
     * @brief 멤버 성분 하나의 수 종류입니다(벡터 · 행렬 · 배열은 그 성분의 종류). 리플렉터가 형식 정보(D3D `D3D_SHADER_VARIABLE_TYPE` · SPIR-V `OpTypeFloat` 등)에서 바로 낸다.
     * @details 4 바이트 칸 하나로 읽을 수 없는 성분(64 · 16 비트, 구조체)은 `Unknown` 이다. 형식 글(`ShaderVariableInfo::describeType`)은 열거자 이름을 반사로 읽는다.
     */
    ENUM()
    enum class ShaderScalarKind : uint8
    {
        Unknown = 0,
        Float,
        Int,
        Uint,
        Bool,
        Count
    };

    /**
     * @brief CB 와 UBO 멤버입니다(이름, 오프셋, 크기, 쓰임, 성분 꼴).
     * @details 형식은 성분 종류 · 행 · 열 칸으로만 든다. 라벨 글을 함께 두면 읽는 쪽이 그 글자를 잘라 형식을 다시 가르게 된다.
     *          행 · 열은 HLSL 선언 꼴이다(`float4` 는 1 × 4, `float4x3` 은 4 × 3, 배열은 원소의 꼴). 구조체 · 모르는 형식은 1 × 1 에 `Unknown` 이다.
     */
    struct SW_API ShaderVariableInfo
    {
        string              _name;
        uint32              _offset{ 0 };
        uint32              _size{ 0 };
        ShaderVariableUsage _usage{ ShaderVariableUsage::Unknown }; ///< 여러 스테이지를 합친 레이아웃에서는 한 스테이지라도 읽으면 `Used`
        ShaderScalarKind    _scalar{ ShaderScalarKind::Unknown };   ///< 성분의 수 종류
        uint8               _rows{ 1 };                             ///< 행 수(벡터 · 스칼라는 1)
        uint8               _columns{ 1 };                          ///< 열 수(벡터의 성분 수)

        /** @brief 행이 둘 이상인 행렬이면 true 입니다. */
        bool isMatrix() const { return _rows > 1; }
        /** @brief 로그 · 디버그 표시용 형식 이름입니다(`Float4` · `Uint` · `Float4x3` · `Unknown`). 판정에는 쓰지 않는다. */
        string describeType() const;
    };
} // namespace sw

namespace sw
{
    /// @brief 상수 버퍼와 스토리지 버퍼 블록입니다.
    struct ShaderBufferInfo
    {
        string                     _name;
        vector<ShaderVariableInfo> _listVariable;
        uint32                     _registerSpace{ 0 }; ///< DX12 register space / Vulkan descriptor set
        uint32                     _bindPoint{ 0 };     ///< 바인딩 슬롯(register bN / binding=N)
        uint32                     _totalSize{ 0 };
    };
} // namespace sw

namespace sw
{
    /// @brief 텍스처, 샘플러, UAV 바인딩 슬롯입니다.
    struct ShaderReflectedBinding
    {
        string            _name;
        ShaderBindingKind _kind{ ShaderBindingKind::Unknown };
        uint32            _registerSpace{ 0 }; ///< DX12 register space / Vulkan descriptor set
        uint32            _bindPoint{ 0 };
        uint32            _bindCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 정점 셰이더 입력 하나입니다(시맨틱과 location).
     * @details DX 는 시맨틱 이름으로 정점 버퍼에 연결하고, Vulkan 과 OpenGL 은 선언 순서로 매긴 location 으로 연결합니다.
     *          그래서 같은 HLSL 이 DX 에서는 맞고 두 백엔드에서만 다른 속성을 읽을 수 있습니다. 계약 검사가
     *          이 목록을 `constant::render::getMeshVertexAttributes` 와 대조합니다. 시스템 값(SV_VertexID 등)은 들어오지 않습니다.
     */
    struct ShaderVertexInputInfo
    {
        string _semantic;           ///< 시맨틱 이름(인덱스 제외, 예: "TEXCOORD")
        uint32 _semanticIndex{ 0 }; ///< 시맨틱 인덱스(TEXCOORD0 → 0)
        uint32 _location{ 0 };      ///< SPIR-V Location / DX 입력 시그니처 레지스터(선언 순서)
    };
} // namespace sw

namespace sw
{
    /// @brief 한 셰이더의 리플렉션 결과입니다(버퍼와 바인딩).
    struct SW_API ShaderReflectionData
    {
        vector<ShaderBufferInfo>       _listConstantBuffer;
        vector<ShaderReflectedBinding> _listResource;
        /// @brief 정점 스테이지의 사용자 입력(시맨틱과 location)입니다. 다른 스테이지는 비어 있습니다.
        vector<ShaderVertexInputInfo> _listVertexInput;
        /**
         * @brief StructuredBuffer<T> 의 원소 레이아웃입니다. 이름은 버퍼 변수 이름, 멤버는 T 의 필드, _totalSize 는 원소 stride 입니다.
         * @details GPUScene 머티리얼 데이터(g_SwMaterials)는 cbuffer 가 아니라 구조 버퍼 원소라, 머티리얼 패커가 여기서
         *          오프셋과 stride 를 읽습니다. stride 는 원래 백엔드마다 다를 수 있습니다(DX 자연 패킹 / SPIR-V std430).
         *          지금은 SPIR-V 도 `-fvk-use-dx-layout` 으로 DX 규칙을 따르지만, 값은 여전히 그 백엔드의 리플렉션에서 읽습니다.
         */
        vector<ShaderBufferInfo> _listStructuredElement;
        /// @brief 컴퓨트 스테이지의 스레드 그룹 크기입니다. 다른 스테이지는 0 입니다.
        RHIThreadGroupSize _groupSize{};
        /**
         * @brief 컴퓨트 스테이지의 groupshared(SPIR-V Workgroup 저장 클래스) 변수 바이트 합입니다. PSO 입구가 장치 한도(`RHIDeviceLimits::_maxComputeSharedMemoryBytes`)와 대조한다.
         * @details SPIR-V 리플렉션만 잰다. D3D 리플렉션은 TGSM 크기를 내지 않고, D3D11 · D3D12 는 한도가 32 KB 로 고정이라 FXC · DXC 가 컴파일에서 막는다. DX 형식은 0 이다.
         */
        uint32 _groupSharedBytes{ 0 };
        /// @brief 푸시 상수 블록(SPIR-V PushConstant 저장 클래스)의 마지막 멤버 끝 바이트입니다. 바인딩 자리가 없어 CB 목록 대신 여기 둔다. SPIR-V 밖은 0 입니다.
        uint32 _pushConstantBytes{ 0 };

        /**
         * @brief 루트 상수 블록(`shaderslot::cbname::kRootConstants`)에서 셰이더가 선언한 마지막 멤버가 끝나는 바이트입니다. 블록이 없으면 0 입니다.
         * @details DX 의 상수 버퍼 크기(16 바이트로 올린 값)가 아니라 멤버 끝이라 C++ 가 쓰는 dword 수와 바로 견준다(`IRHICommandContext` 의 개발 구성 대조).
         *          Vulkan 은 블록이 푸시 상수라 `_pushConstantBytes` 를, 나머지 백엔드는 상수 버퍼 흉내인 CB 목록을 읽는다. 쓰지 않는 블록을 컴파일러가 지운 셰이더는 0 이다.
         */
        [[nodiscard]] uint32 findRootConstantBytes() const;

        /**
         * @brief SPIR-V 바인딩 번호(종류별 시프트 + 레지스터)를 레지스터 번호로 되돌리고 읽기 · 쓰기 구조버퍼를 번호 띠로 가릅니다. DX 는 그대로입니다.
         * @details 바인더 · 머티리얼 패커 · 버퍼 보기는 DX 와 같은 레지스터 번호를 본다(`IRHIPassCommandList::bindStructuredBuffer`).
         *          WebGPU 는 그룹 0 의 b · t · s · u 띠를 모두 빼고 `reflect` 가 부른다. Vulkan(t 16.. · u 32..) · GL(u 16.. · 이미지 유닛)은 구조버퍼 · RW 텍스처만 고치고,
         *          계약 검사(`ShaderBindingValidatorIssue`)가 네이티브 번호를 본 뒤 레이아웃 캐시가 부른다.
         */
        void toRegisterNumbers( RHIBackend targetFormat );

        /**
         * @brief 바이트코드에서 리플렉션 데이터를 뽑습니다(DXC · FXC · SPIR-V · WebGPU 꾸러미).
         * @return 빈 바이트코드 · 읽을 수 없는 형식 · 이 플랫폼에 없는 리플렉터는 오류입니다 — 빈 결과로 물러나지 않는다(빈 레이아웃으로 PSO 가 서면 슬롯이 조용히 빠진다).
         */
        [[nodiscard]] static expected<ShaderReflectionData> reflect( const vector<uint8>& bytecode, RHIBackend targetFormat );
    };
} // namespace sw
