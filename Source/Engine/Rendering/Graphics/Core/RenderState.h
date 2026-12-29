/**
 * @file RenderState.h
 * @brief 패스와 머티리얼이 함께 쓰는 렌더 상태 값 형식과 그 열거(블렌드 · 깊이 · 스텐실 · 래스터)입니다. 블렌드 타깃 · 깊이 · 래스터 · 스텐실을 한 벌로 묶어 `RHIPipelineStateDesc` 가 품습니다.
 * @details 머티리얼 · 파이프라인 XML 이 적고 PSO 가 품는 저작 어휘라 RHI 폴더 밖에 둔다. 게임이 보는 머티리얼 헤더가 RHI 헤더를 include 하지 않는다(타깃 가드).
 *          열거 이름에 `RHI` 머리를 붙이지 않는다(유니티 `CullMode` · `BlendOp` 자리, 옛 `RHI*` 이름은 `_bannedNames`). 깊이 · 스텐실 비교는 `CompareOp` 하나다.
 *          칸을 더할 곳은 이 파일 하나다. XML 읽기 · 쓰기는 리플렉션이, 해시 · 비교 · 합치기는 바이트가 따라온다. 그래서 형식에 패딩이 없어야 한다(아래 static_assert).
 *          언리얼의 `FGraphicsPipelineStateInitializer` 의 상태 칸과 유니티 ShaderLab 의 렌더 상태 블록(Blend · ZTest · Cull · Stencil)을 한 자리에 모은 것이다(기억에 의존한 비교).
 *          마스크 · 참조 값이 면마다 있지 않고 하나인 것은 D3D 가 그렇기 때문이다(언리얼 · 유니티도 같다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/EngineConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief beginRenderPass 와 PSO 가 동시에 바인딩할 수 있는 컬러 RT 의 최대 개수입니다(MRT).
     * @details G버퍼 판 3 이 여섯 장(알베도 · 노멀 · 머티리얼 · 속도 · 사용자 칸 · 장면 색)이라 8 이다 — DX11 · DX12 · GL(최소 8) · WebGPU(기본 한도 8)가 보장하고,
     *          Vulkan 은 장치 한도(`maxColorAttachments`, 최소 4)를 기동 때 확인한다.
     */
    inline constexpr uint32 kMaxColorAttachments = 8;

    /**
     * @enum BlendMode
     * @brief 배치를 불투명 목록과 반투명 목록 중 어디로 보내는지의 분류입니다. 블렌드 계수는 여기 없다(`BlendTargetState`).
     * @details 리플렉션 enum 이다. 메시 컴포넌트의 `_blendMode` PROPERTY 가 이 이름으로 저장된다. `ENUM()` 을 빼면 직렬화기가 이름을
     *          몰라 `"null"` 로 적고, 읽을 때 불투명으로 돌아간다(언리얼 `EBlendMode` 도 UENUM 이다). 머티리얼은 `MaterialAlphaMode` 로 고르고 이 값은 거기서 나온다.
     */
    ENUM()
    enum class BlendMode : uint8
    {
        Opaque      = 0,
        Transparent = 1, ///< 반투명 배치 목록으로 간다
    };

    /**
     * @enum FillMode
     * @brief 래스터라이저의 채우기 방식(솔리드, 와이어프레임)입니다.
     */
    ENUM()
    enum class FillMode : uint8
    {
        Solid,     ///< 일반 채우기
        Wireframe, ///< 와이어프레임
    };

    /**
     * @enum CullMode
     * @brief 면 컬링 방식입니다.
     */
    ENUM()
    enum class CullMode : uint8
    {
        None,  ///< 컬링 없음(양면)
        Front, ///< 전면 컬링
        Back,  ///< 후면 컬링
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum FrontFace
     * @brief 앞면으로 치는 삼각형의 감김 방향입니다. 기본은 시계 방향이다(D3D 기본값, 네 백엔드가 여기에 맞춘다).
     */
    ENUM()
    enum class FrontFace : uint8
    {
        Clockwise,
        CounterClockwise,
    };

    /**
     * @enum StencilOp
     * @brief 스텐실 값을 바꾸는 연산입니다.
     */
    ENUM()
    enum class StencilOp : uint8
    {
        Keep,
        Zero,
        Replace,        ///< 참조 값으로 바꾼다
        IncrementClamp, ///< 1 올리고 255 에서 멈춘다
        DecrementClamp, ///< 1 내리고 0 에서 멈춘다
        Invert,
        IncrementWrap,
        DecrementWrap,
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum BlendFactor
     * @brief 블렌드 계수입니다. `Src1` 계열(듀얼 소스)은 셰이더 출력 규약이 없어 두지 않는다.
     */
    ENUM()
    enum class BlendFactor : uint8
    {
        Zero,
        One,
        SrcColor,
        InvSourceColor,
        SrcAlpha,
        InvSourceAlpha,
        DstColor,
        InvDestinationColor,
        DstAlpha,
        InvDestinationAlpha,
        SrcAlphaSaturate,
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum BlendOp
     * @brief 블렌드 연산입니다. `Min` · `Max` 는 계수를 보지 않는다(네 API 가 같다).
     */
    ENUM()
    enum class BlendOp : uint8
    {
        Add,
        Subtract,
        ReverseSubtract,
        Min,
        Max,
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum ColorWriteMask
     * @brief 컬러 첨부에 쓰는 채널입니다. 값이 곧 비트(R 1 · G 2 · B 4 · A 8)이고 D3D · Vulkan 의 쓰기 마스크와 같다.
     * @details 조합마다 이름을 두어 XML 이 글자 그대로 적는다(`RGB`). 깃발 표기를 따로 두지 않아 받는 철자가 이 표 하나다.
     */
    ENUM()
    enum class ColorWriteMask : uint8
    {
        None = 0,
        R    = 1,
        G    = 2,
        RG   = 3,
        B    = 4,
        RB   = 5,
        GB   = 6,
        RGB  = 7,
        A    = 8,
        RA   = 9,
        GA   = 10,
        RGA  = 11,
        BA   = 12,
        RBA  = 13,
        GBA  = 14,
        RGBA = 15,
    };

    /**
     * @struct BlendTargetState
     * @brief 컬러 첨부 하나의 블렌드입니다(색 · 알파 분리, 쓰기 마스크). XML 은 프리셋 이름(`engine/render/blend_presets/default.blendpresets.xml`) 또는 이 칸들로 적습니다.
     */
    REFLECT()
    struct SW_API BlendTargetState
    {
        REFLECT_BODY();

        PROPERTY()
        BlendFactor _sourceColor{ BlendFactor::One };
        PROPERTY()
        BlendFactor _destinationColor{ BlendFactor::Zero };
        PROPERTY()
        BlendOp _colorOp{ BlendOp::Add };
        PROPERTY()
        BlendFactor _sourceAlpha{ BlendFactor::One };
        PROPERTY()
        BlendFactor _destinationAlpha{ BlendFactor::Zero };
        PROPERTY()
        BlendOp _alphaOp{ BlendOp::Add };
        PROPERTY()
        ColorWriteMask _colorWriteMask{ ColorWriteMask::RGBA };
        PROPERTY()
        uint8                  _bEnableBlend  : 1; ///< 꺼져 있으면 계수를 보지 않고 덮어쓴다
        [[maybe_unused]] uint8 _reservedFlags : 7;

        /** @brief 불투명(블렌드 꺼짐, 모든 채널 쓰기)으로 만듭니다. */
        BlendTargetState() noexcept;
        /** @brief 곧은 알파입니다(색 SrcAlpha / InvSourceAlpha, 알파 One / InvSourceAlpha). 코드가 짓는 PSO 가 쓰며 데이터의 `Transparent` 프리셋과 같아야 한다(테스트). */
        [[nodiscard]] static BlendTargetState makeStraightAlpha() noexcept;
        /** @brief 프리멀티플라이 알파입니다(색 · 알파 One / InvSourceAlpha). 코드가 짓는 PSO 가 쓰며 데이터의 `Premultiplied` 프리셋과 같아야 한다(테스트). */
        [[nodiscard]] static BlendTargetState makePremultipliedAlpha() noexcept;

        /** @brief 칸이 모두 같으면 true 입니다. */
        [[nodiscard]] bool operator==( const BlendTargetState& other ) const noexcept;
        [[nodiscard]] bool operator!=( const BlendTargetState& other ) const noexcept { return ( *this == other ) == false; }
        /** @brief 받아 줄 수 없는 조합의 이유입니다. 맞으면 nullptr 입니다(알파 계수 자리에 색 계수를 적은 것 — D3D 가 PSO 를 거절한다). */
        [[nodiscard]] const utf8* findInvalidReason() const noexcept;
    };
    static_assert( sizeof( BlendTargetState ) == 8, "the blend target is hashed and compared as bytes - it must have no padding" );

    /**
     * @struct FixedRenderState
     * @brief 렌더 타깃 수와 상관없는 렌더 상태입니다(깊이 · 래스터 · 스텐실). 파이프라인 XML 의 패스와 머티리얼 XML 의 루트에 같은 칸으로 적습니다.
     * @details 기본값은 패스의 일반적인 값이다(뒷면 컬링, 깊이 테스트 · 쓰기, LessEqual, 깊이 클립, 스텐실 꺼짐). 칸을 더하면 패딩이 생기지 않게 `_arrReserved` 로 맞춘다.
     */
    REFLECT()
    struct SW_API FixedRenderState
    {
        REFLECT_BODY();

        /**
         * @brief 깊이 바이어스입니다. 깊이 테스트 전에 래스터 깊이에 더합니다(음수면 카메라 쪽). 둘 다 0 이면 없습니다.
         * @details 상수 칸은 깊이 형식의 최소 단위(D24 는 2^-24) 배수이고 기울기 칸은 삼각형의 최대 깊이 기울기에 곱한다. D3D `DepthBias` · `SlopeScaledDepthBias`,
         *          Vulkan `depthBiasConstantFactor` · `depthBiasSlopeFactor`, GL `glPolygonOffset( factor, units )` 가 같은 식이다. 같은 삼각형을 선으로 겹쳐 그릴 때
         *          (보기 모드 ShadedWireframe) 선이 면과 z-fighting 하지 않게 한다.
         */
        PROPERTY()
        int32 _depthBias{ 0 };
        PROPERTY()
        float32 _slopeScaledDepthBias{ 0.0f };

        PROPERTY()
        CullMode _cullMode{ CullMode::Back };
        PROPERTY()
        FillMode _fillMode{ FillMode::Solid };
        PROPERTY()
        FrontFace _frontFace{ FrontFace::Clockwise };
        PROPERTY()
        CompareOp _depthCompare{ CompareOp::LessEqual }; ///< LessEqual 이 기본이다. Less 로 두면 깊이 프리패스 뒤 같은 깊이를 다시 그리는 기본 패스가 모두 탈락한다

        PROPERTY()
        uint8 _bEnableDepthTest : 1; ///< 깊이 첨부를 붙이는지이기도 하다(꺼지면 PSO 의 깊이 형식이 없다). 머티리얼은 덮을 수 없다 — 항상 통과는 `_depthCompare` 의 `Always` 다
        PROPERTY()
        uint8 _bEnableDepthWrite : 1;
        PROPERTY()
        uint8 _bEnableDepthClip : 1; ///< 끄면 가까운 · 먼 평면 밖의 기하를 평면에 눌러 그린다(Vulkan 은 장치 기능 `depthClamp` 이 필요하다)
        PROPERTY()
        uint8                  _bEnableStencil : 1; ///< 스텐실 테스트. 깊이 테스트가 켜져 있어야 첨부가 있다
        [[maybe_unused]] uint8 _reservedFlags  : 4;

        PROPERTY()
        uint8 _stencilRef{ 0 };
        PROPERTY()
        uint8 _stencilReadMask{ 0xFF };
        PROPERTY()
        uint8 _stencilWriteMask{ 0xFF };

        PROPERTY()
        StencilOp _stencilFrontFail{ StencilOp::Keep };
        PROPERTY()
        StencilOp _stencilFrontDepthFail{ StencilOp::Keep };
        PROPERTY()
        StencilOp _stencilFrontPass{ StencilOp::Keep };
        PROPERTY()
        CompareOp _stencilFrontCompare{ CompareOp::Always };
        PROPERTY()
        StencilOp _stencilBackFail{ StencilOp::Keep };
        PROPERTY()
        StencilOp _stencilBackDepthFail{ StencilOp::Keep };
        PROPERTY()
        StencilOp _stencilBackPass{ StencilOp::Keep };
        PROPERTY()
        CompareOp _stencilBackCompare{ CompareOp::Always };

        /**
         * @brief 엔진이 예약한 스텐실 비트입니다. 실루엣 마스크 패스(HighlightOccludedMask)가 세우고 실루엣 패스(HighlightOccluded)가 읽는다(파이프라인 XML 의 `_stencilRef="128"`).
         * @details 머티리얼은 이 비트를 참조 값 · 마스크에 적을 수 없고, 마스크를 적지 않으면 이 비트를 뺀 값이 된다(`MaterialXML::parseRenderProperties`). 언리얼도 엔진 스텐실 비트를 예약한다.
         */
        static constexpr uint8 kReservedStencilBits = 0x80u;

        /** @brief 패스의 일반적인 값(클래스 설명)으로 만듭니다. */
        FixedRenderState() noexcept;

        /** @brief 칸이 모두 같으면 true 입니다. */
        [[nodiscard]] bool operator==( const FixedRenderState& other ) const noexcept;
        [[nodiscard]] bool operator!=( const FixedRenderState& other ) const noexcept { return ( *this == other ) == false; }
        /** @brief 받아 줄 수 없는 조합의 이유입니다. 맞으면 nullptr 입니다. 패스와 머티리얼의 합친 결과에 함께 쓰는 규칙이다. */
        [[nodiscard]] const utf8* findInvalidReason() const noexcept;
    };
    static_assert( sizeof( FixedRenderState ) == 24, "the fixed render state is hashed, compared and overlaid as bytes - it must have no padding" );

    /**
     * @struct RenderState
     * @brief PSO 하나의 렌더 상태 전체입니다(`RHIPipelineStateDesc::_renderState`). 네 백엔드가 이것만 읽습니다.
     */
    struct SW_API RenderState : FixedRenderState
    {
        BlendTargetState _arrBlendTarget[kMaxColorAttachments]; ///< 렌더 타깃마다의 블렌드. 쓰지 않는 칸은 기본값이다

        /** @brief 칸이 모두 같으면 true 입니다. */
        [[nodiscard]] bool operator==( const RenderState& other ) const noexcept;
        [[nodiscard]] bool operator!=( const RenderState& other ) const noexcept { return ( *this == other ) == false; }
        /** @brief 바이트를 접은 해시입니다. 실수 칸만 -0 · NaN 을 맞춘다. 칸을 더해도 따라온다. */
        [[nodiscard]] uint64 computeHash() const noexcept;
        /** @brief 모든 렌더 타깃의 블렌드를 @p target 으로 둡니다. */
        void setAllBlendTargets( const BlendTargetState& target ) noexcept;
        /** @brief 한 타깃이라도 블렌드가 켜져 있으면 true 입니다. */
        [[nodiscard]] bool isAnyBlendEnabled() const noexcept;

        /** @brief 이 분류의 배치에 디더 변형(등장 · LOD 전환 · 카메라 가림)이 있는지입니다 — 투명은 정렬 · 블렌드가 있어 디더하지 않는다. 배치 만들기 · PSO 미리 만들기 · 셰이더 쿠커가 이 판정 하나를 본다. */
        static constexpr bool supportsFadeDither( BlendMode blendMode )
        { return blendMode != BlendMode::Transparent; }
    };
    static_assert( sizeof( RenderState ) == sizeof( FixedRenderState ) + sizeof( BlendTargetState ) * kMaxColorAttachments, "RenderState is compared as bytes - it must have no padding" );

    /**
     * @enum OpaqueDrawOrder
     * @brief 불투명 그리기의 띠입니다 — 이미 그려진 것에 기대는 렌더 상태는 뒤 띠로 간다(유니티 Geometry 큐 뒤의 큐 · 언리얼 커스텀 깊이 · 스텐실 패스 자리).
     * @details 띠는 머티리얼이 덮은 렌더 상태에서 나온다(`RenderStateOverride::classifyOpaqueDrawOrder`) — 차례(`renderQueue`)를 적지 않아도 바닥 뒤에 그려진다.
     *          같은 띠 안의 순서만 차례 → 퍼뮤테이션 해시가 정한다. 띠가 없으면 순서에 기대는 머티리얼이 해시 순서로 먼저 그려져 지운 색 · 빈 스텐실 위에 그렸다.
     */
    ENUM()
    enum class OpaqueDrawOrder : uint8
    {
        Ordinary,     ///< 모든 색 채널을 덮어쓰고 보통 깊이 비교(Less · LessEqual)로 그린다 — 순서와 상관없다
        StencilWrite, ///< 스텐실을 쓰기만 한다(마스크) — 그것을 읽는 띠보다 먼저다
        ReadsTarget,  ///< 그려진 것을 읽거나 일부만 덮는다(채널 일부 쓰기 · 블렌드 · 스텐실 비교 · 깊이 Always 등 · 깊이 쓰기 끔) — 맨 뒤다
    };

    /**
     * @struct RenderStateOverride
     * @brief 패스의 렌더 상태 위에 머티리얼이 적은 칸만 덮는 값입니다. 적지 않은 칸은 패스의 것이 남습니다.
     * @details 어느 칸을 적었는지는 칸마다 "적지 않음" 값을 두는 대신 비트 마스크로 든다. 같은 XML 을 0 으로 채운 값과 1 로 채운 값 위에 읽어 두 값이 같은 비트가 곧 적은 칸이다
     *          (`makeFromReads`). 그래서 enum 에 `Inherit` 같은 값이 들어가 백엔드까지 새지 않고, 칸을 더해도 읽기 · 합치기 · 쓰기 · 해시가 그대로 따라온다.
     *          언리얼 머티리얼 인스턴스의 Base Property Overrides(칸마다 켜는 체크) 자리다.
     */
    struct SW_API RenderStateOverride
    {
        /**
         * @enum Scope
         * @brief 패스 종류가 머티리얼에게 내주는 칸의 범위입니다(표: `docs/agents/Rendering.md`, 고르는 쪽 `RenderPassTraitFlag::MaterialFixedState` 등).
         */
        ENUM()
        enum class Scope : uint8
        {
            CullOnly,      ///< 컬 · 앞면 방향만(그림자 · 깊이 프리패스 — 모양이 색 패스와 같아야 한다)
            FixedState,    ///< 렌더 타깃과 상관없는 칸 모두(G버퍼 — 첨부 셋의 블렌드는 머티리얼의 것이 아니다)
            FixedAndBlend, ///< 블렌드까지 모두(포워드 · 반투명)
        };

        FixedRenderState _values;                               ///< 적은 칸의 값. 적지 않은 칸의 비트는 0 이다
        FixedRenderState _mask;                                 ///< 적은 칸의 비트가 1 이다
        BlendTargetState _arrBlendTarget[kMaxColorAttachments]; ///< `_blendTargetCount` 칸만 쓴다
        uint8            _blendTargetCount;                     ///< 0 이면 패스의 블렌드를 그대로 쓴다. 1 이면 모든 타깃에 같은 값이다
        uint8            _arrReserved[3];

        /** @brief 아무것도 덮지 않는 값으로 만듭니다. */
        RenderStateOverride() noexcept;

        /**
         * @brief 같은 XML 을 0 으로 채운 값(@p readOverZeros)과 1 로 채운 값(@p readOverOnes) 위에 읽은 결과로 만듭니다(`makeFilledState`). 두 값이 같은 비트가 적은 칸입니다.
         */
        [[nodiscard]] static RenderStateOverride makeFromReads( const FixedRenderState& readOverZeros, const FixedRenderState& readOverOnes ) noexcept;
        /** @brief 모든 바이트가 @p byteValue 인 값입니다(`makeFromReads` 의 읽을 바탕). */
        [[nodiscard]] static FixedRenderState makeFilledState( uint8 byteValue ) noexcept;
        /** @brief 적은 칸이 하나라도 있거나 블렌드를 덮으면 true 입니다. */
        [[nodiscard]] bool hasAny() const noexcept;
        /** @brief `_bEnableDepthTest` 를 적었으면 true 입니다(비트필드라 주소를 받지 않는다). */
        [[nodiscard]] bool hasDepthTestField() const noexcept { return _mask._bEnableDepthTest != 0; }
        /**
         * @brief @p passState 위에 덮은 값을 돌려줍니다. 패스 → 머티리얼 순서입니다.
         * @details 표의 규칙: 범위(@p scope) 밖 칸은 패스의 것이다. 패스가 뒷면 컬링이 아니면 컬은 패스의 것이다(뒤집은 껍질 외곽선은 양면 머티리얼도 앞면을 잘라야 외곽선이다).
         *          깊이 첨부가 없는 패스(`_bEnableDepthTest` 꺼짐)는 깊이 · 스텐실 칸을 받지 않는다 — 붙일 첨부가 없다. 깊이 테스트 칸 자체는 언제나 패스의 것이다(첨부와 함께 움직인다).
         */
        [[nodiscard]] RenderState applyTo( const RenderState& passState, Scope scope ) const noexcept;
        /** @brief 덮은 칸으로 불투명 그리기 띠를 정합니다(`OpaqueDrawOrder`). 덮지 않은 칸은 패스의 보통 값이라 띠를 바꾸지 않는다. */
        [[nodiscard]] OpaqueDrawOrder classifyOpaqueDrawOrder() const noexcept;
        /** @brief 덮는 칸 · 값의 해시입니다. 머티리얼의 배치 키와 PSO 변형 키에 들어갑니다. */
        [[nodiscard]] uint64 computeHash() const noexcept;
    };
    static_assert( sizeof( RenderStateOverride ) == sizeof( FixedRenderState ) * 2 + sizeof( BlendTargetState ) * kMaxColorAttachments + 4, "the override is hashed as bytes - it must have no padding" );
} // namespace sw
