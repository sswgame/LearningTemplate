#include "pch.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        struct RenderStateInternal
        {
            /** @brief 알파 계수로 쓸 수 없는 색 계수이면 true 입니다. */
            static constexpr bool isColorOnlyFactor( BlendFactor factor )
            {
                return factor == BlendFactor::SrcColor || factor == BlendFactor::InvSourceColor || factor == BlendFactor::DstColor || factor == BlendFactor::InvDestinationColor;
            }

            /** @brief 형식의 바이트가 @p rhs 와 모두 같으면 true 입니다. 패딩이 없는 형식만 받는다(헤더의 static_assert). */
            template <typename T>
            static bool isSameBytes( const T& lhs, const T& rhs ) noexcept
            {
                return Memory::compare( &lhs, &rhs, sizeof( T ) ) == 0;
            }

            /** @brief 패딩 없는 형식(헤더의 static_assert)의 바이트를 접습니다. 칸을 더해도 따라온다. */
            template <typename T>
            static void foldBytes( Hasher& hasher, const T& value ) noexcept
            {
                hasher.add( reinterpret_cast<const uint8*>( &value ), sizeof( T ) );
            }

            /** @brief 값 상태를 바이트로 접습니다. 실수 칸(`_slopeScaledDepthBias`)만 값 `add` 와 같은 규칙으로 -0 · NaN 을 맞춘 사본을 접는다. */
            static void hashCombineValueBytes( Hasher& hasher, FixedRenderState state ) noexcept
            {
                if ( state._slopeScaledDepthBias == 0.0f )
                    state._slopeScaledDepthBias = 0.0f;
                if ( MathUtil::isNan( state._slopeScaledDepthBias ) )
                    state._slopeScaledDepthBias = std::numeric_limits<float32>::quiet_NaN();
                foldBytes( hasher, state );
            }
        };
    } // namespace

    BlendTargetState::BlendTargetState() noexcept
        : _bEnableBlend{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    BlendTargetState BlendTargetState::makeStraightAlpha() noexcept
    {
        BlendTargetState target{};
        target._bEnableBlend     = SW_TRUE;
        target._sourceColor      = BlendFactor::SrcAlpha;
        target._destinationColor = BlendFactor::InvSourceAlpha;
        target._sourceAlpha      = BlendFactor::One;
        target._destinationAlpha = BlendFactor::InvSourceAlpha;
        return target;
    }

    BlendTargetState BlendTargetState::makePremultipliedAlpha() noexcept
    {
        BlendTargetState target{};
        target._bEnableBlend     = SW_TRUE;
        target._sourceColor      = BlendFactor::One;
        target._destinationColor = BlendFactor::InvSourceAlpha;
        target._sourceAlpha      = BlendFactor::One;
        target._destinationAlpha = BlendFactor::InvSourceAlpha;
        return target;
    }

    bool BlendTargetState::operator==( const BlendTargetState& other ) const noexcept
    {
        return RenderStateInternal::isSameBytes( *this, other );
    }

    const utf8* BlendTargetState::findInvalidReason() const noexcept
    {
        if ( RenderStateInternal::isColorOnlyFactor( _sourceAlpha ) || RenderStateInternal::isColorOnlyFactor( _destinationAlpha ) )
            return "an alpha blend factor cannot be a color factor (SrcColor, InvSourceColor, DstColor, InvDestinationColor)";
        return nullptr;
    }

    FixedRenderState::FixedRenderState() noexcept
        : _bEnableDepthTest{ SW_TRUE }
        , _bEnableDepthWrite{ SW_TRUE }
        , _bEnableDepthClip{ SW_TRUE }
        , _bEnableStencil{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    bool FixedRenderState::operator==( const FixedRenderState& other ) const noexcept
    {
        return RenderStateInternal::isSameBytes( *this, other );
    }

    const utf8* FixedRenderState::findInvalidReason() const noexcept
    {
        if ( _bEnableDepthWrite != SW_FALSE && _bEnableDepthTest == SW_FALSE )
            return "depth write needs the depth test";
        if ( _bEnableStencil != SW_FALSE && _bEnableDepthTest == SW_FALSE )
            return "the stencil test needs the depth test - it is what binds the depth-stencil attachment (use a depth compare of Always to pass every pixel)";
        const bool bDepthBias = _depthBias != 0 || _slopeScaledDepthBias != 0.0f;
        if ( bDepthBias && _bEnableDepthTest == SW_FALSE )
            return "a depth bias needs the depth test";
        return nullptr;
    }

    bool RenderState::operator==( const RenderState& other ) const noexcept
    {
        return RenderStateInternal::isSameBytes( *this, other );
    }

    uint64 RenderState::computeHash() const noexcept
    {
        Hasher hasher;
        RenderStateInternal::hashCombineValueBytes( hasher, static_cast<const FixedRenderState&>( *this ) ); // 블렌드 칸은 아래에서 따로 접는다
        RenderStateInternal::foldBytes( hasher, _blendTargetArray );
        return hasher.finish();
    }

    void RenderState::setAllBlendTargets( const BlendTargetState& target ) noexcept
    {
        for ( BlendTargetState& entry : _blendTargetArray )
        {
            entry = target;
        }
    }

    bool RenderState::isAnyBlendEnabled() const noexcept
    {
        return ContainerUtil::containsIf( _blendTargetArray, []( const BlendTargetState& entry )
        { return entry._bEnableBlend != SW_FALSE; } );
    }

    RenderStateOverride::RenderStateOverride() noexcept
        : _values{ makeFilledState( 0 ) }
        , _mask{ makeFilledState( 0 ) }
        , _blendTargetArray{}
        , _blendTargetCount{ 0 }
        , _reservedArray{ 0, 0, 0 }
    {
    }

    FixedRenderState RenderStateOverride::makeFilledState( uint8 byteValue ) noexcept
    {
        FixedRenderState state{};
        Memory::set( &state, byteValue, sizeof( FixedRenderState ) );
        return state;
    }

    RenderStateOverride RenderStateOverride::makeFromReads( const FixedRenderState& readOverZeros, const FixedRenderState& readOverOnes ) noexcept
    {
        RenderStateOverride result{};
        const uint8*        pZeros  = reinterpret_cast<const uint8*>( &readOverZeros );
        const uint8*        pOnes   = reinterpret_cast<const uint8*>( &readOverOnes );
        uint8*              pValues = reinterpret_cast<uint8*>( &result._values );
        uint8*              pMask   = reinterpret_cast<uint8*>( &result._mask );
        for ( size_t byteIndex = 0; byteIndex < sizeof( FixedRenderState ); ++byteIndex )
        {
            const uint8 written = static_cast<uint8>( ~( pZeros[byteIndex] ^ pOnes[byteIndex] ) );
            pMask[byteIndex]    = written;
            pValues[byteIndex]  = static_cast<uint8>( pZeros[byteIndex] & written );
        }
        return result;
    }

    bool RenderStateOverride::hasAny() const noexcept
    {
        return _blendTargetCount != 0 || _mask != makeFilledState( 0 );
    }

    OpaqueDrawOrder RenderStateOverride::classifyOpaqueDrawOrder() const noexcept
    {
        // 보통 불투명 패스(기본 상태: 깊이 테스트 · 쓰기, LessEqual, 블렌드 끔) 위에 덮은 결과로 본다. 덮지 않은 칸은 보통 값이라 띠를 바꾸지 않는다.
        const RenderState state = applyTo( RenderState{}, Scope::FixedAndBlend );
        // 색: 모든 타깃이 RGB 를 다 덮어쓰면(알파만 빼는 것은 덮어쓰기다) 순서와 상관없다. 아무 채널도 쓰지 않는 타깃은 깊이 · 스텐실만 남기는 가리개다.
        bool bReadsTarget = false;
        for ( const BlendTargetState& target : state._blendTargetArray )
        {
            const uint8 rgbBits  = static_cast<uint8>( target._colorWriteMask ) & static_cast<uint8>( ColorWriteMask::RGB );
            const bool  bPartial = target._colorWriteMask != ColorWriteMask::None && rgbBits != static_cast<uint8>( ColorWriteMask::RGB );
            bReadsTarget         = bReadsTarget || target._bEnableBlend != 0 || bPartial;
        }
        // 깊이: Less · LessEqual 밖의 비교(Equal · Greater · Always …)는 앞에 그려진 깊이에 기댄다. 깊이를 쓰지 않는 불투명은 뒤에 그려진 것이 덮는다(스텐실 마스크는 아래 띠).
        const bool bOrderedDepth = state._depthCompare == CompareOp::Less || state._depthCompare == CompareOp::LessEqual;
        const bool bStencil      = state._bEnableStencil != 0;
        bReadsTarget             = bReadsTarget || bOrderedDepth == false || ( state._bEnableDepthWrite == 0 && bStencil == false );
        // 스텐실: 비교하면 읽는다(뒤 띠), 비교 없이 바꾸기만 하면 마스크다(읽는 띠 앞).
        const bool bStencilReads = bStencil && ( state._stencilFrontCompare != CompareOp::Always || state._stencilBackCompare != CompareOp::Always );
        const bool bStencilWrites =
            bStencil && state._stencilWriteMask != 0 &&
            ( state._stencilFrontPass != StencilOp::Keep || state._stencilBackPass != StencilOp::Keep || state._stencilFrontFail != StencilOp::Keep ||
              state._stencilBackFail != StencilOp::Keep || state._stencilFrontDepthFail != StencilOp::Keep || state._stencilBackDepthFail != StencilOp::Keep );
        OpaqueDrawOrder band = OpaqueDrawOrder::Ordinary;
        if ( bReadsTarget || bStencilReads )
            band = OpaqueDrawOrder::ReadsTarget;
        else if ( bStencilWrites )
            band = OpaqueDrawOrder::StencilWrite;
        return band;
    }

    RenderState RenderStateOverride::applyTo( const RenderState& passState, Scope scope ) const noexcept
    {
        // 먼저 범위와 상관없이 바이트를 덮은 뒤, 표가 패스의 것으로 정한 칸을 되돌린다 — 칸을 더해도 덮는 일이 따라오고, 되돌릴 칸만 여기 적는다.
        RenderState  merged  = passState;
        const uint8* pValues = reinterpret_cast<const uint8*>( &_values );
        const uint8* pMask   = reinterpret_cast<const uint8*>( &_mask );
        uint8*       pMerged = reinterpret_cast<uint8*>( static_cast<FixedRenderState*>( &merged ) );
        for ( size_t byteIndex = 0; byteIndex < sizeof( FixedRenderState ); ++byteIndex )
        {
            pMerged[byteIndex] = static_cast<uint8>( ( pMerged[byteIndex] & static_cast<uint8>( ~pMask[byteIndex] ) ) | pValues[byteIndex] );
        }

        if ( scope == Scope::CullOnly )
        {
            const CullMode  cullMode                 = merged._cullMode;
            const FrontFace frontFace                = merged._frontFace;
            static_cast<FixedRenderState&>( merged ) = static_cast<const FixedRenderState&>( passState );
            merged._cullMode                         = cullMode;
            merged._frontFace                        = frontFace;
        }
        // 뒤집은 껍질(앞면 컬링)처럼 패스가 정한 컬은 머티리얼이 풀지 않는다(언리얼 Two Sided 도 외곽선 패스의 앞면 컬링을 풀지 않는다). 컬이 없는 패스는 더 켤 수 없다.
        if ( passState._cullMode != CullMode::Back )
            merged._cullMode = passState._cullMode;
        // 깊이 테스트는 첨부와 함께 움직인다 — PSO 의 깊이 형식과 렌더 패스가 어긋나지 않게 언제나 패스의 값이다.
        merged._bEnableDepthTest = passState._bEnableDepthTest;
        if ( passState._bEnableDepthTest == SW_FALSE )
        {
            // 붙일 첨부가 없다. 스텐실 · 깊이 쓰기는 받지 않는다.
            merged._bEnableDepthWrite    = passState._bEnableDepthWrite;
            merged._bEnableStencil       = passState._bEnableStencil;
            merged._depthBias            = passState._depthBias;
            merged._slopeScaledDepthBias = passState._slopeScaledDepthBias;
        }

        if ( scope == Scope::FixedAndBlend && _blendTargetCount > 0 )
        {
            for ( uint32 targetIndex = 0; targetIndex < kMaxColorAttachments; ++targetIndex )
            {
                merged._blendTargetArray[targetIndex] = _blendTargetArray[_blendTargetCount == 1 ? 0u : ( targetIndex < _blendTargetCount ? targetIndex : _blendTargetCount - 1u )];
            }
        }
        return merged;
    }

    uint64 RenderStateOverride::computeHash() const noexcept
    {
        // 쓰지 않는 블렌드 칸은 기본값이라(읽을 때 그 칸만 채운다) 모두 접어도 같은 값은 같은 해시다.
        Hasher hasher;
        RenderStateInternal::hashCombineValueBytes( hasher, _values );
        RenderStateInternal::foldBytes( hasher, _mask ); // 마스크의 실수 칸은 비트 마스크라 -0 · NaN 으로 맞추면 다른 마스크가 겹친다
        RenderStateInternal::foldBytes( hasher, _blendTargetArray );
        return hasher.add( _blendTargetCount ).finish();
    }
} // namespace sw
