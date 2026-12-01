#include "pch.h"

#include "Engine/Graphics/RenderState/RenderState.h"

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

            // 아래 fold 함수가 접는 형식의 크기다. 칸을 더하면 크기가 바뀌어 구조체 뒤 static_assert 가 멈춘다. fold 함수에 그 칸을 더한 뒤 이 값을 고친다.
            static constexpr size_t kFoldedFixedStateBytes   = 24;
            static constexpr size_t kFoldedBlendTargetBytes  = 8;
            static constexpr size_t kFoldedOverrideTailBytes = 4; ///< `_blendTargetCount` 와 `_arrReserved`

            /** @brief 실수 칸(`_slopeScaledDepthBias`)을 뺀 칸을 접습니다. 실수 칸은 값이면 값 `add`, 비트 마스크면 비트로 부르는 쪽이 넣는다. */
            static void foldFixedExceptFloat( Hasher& hasher, const FixedRenderState& state ) noexcept
            {
                hasher.add( state._depthBias ).add( state._cullMode ).add( state._fillMode ).add( state._frontFace ).add( state._depthCompare );
                hasher.add( static_cast<uint8>( state._bEnableDepthTest ) ).add( static_cast<uint8>( state._bEnableDepthWrite ) );
                hasher.add( static_cast<uint8>( state._bEnableDepthClip ) ).add( static_cast<uint8>( state._bEnableStencil ) );
                hasher.add( state._stencilRef ).add( state._stencilReadMask ).add( state._stencilWriteMask );
                hasher.add( state._stencilFrontFail ).add( state._stencilFrontDepthFail ).add( state._stencilFrontPass ).add( state._stencilFrontCompare );
                hasher.add( state._stencilBackFail ).add( state._stencilBackDepthFail ).add( state._stencilBackPass ).add( state._stencilBackCompare );
            }

            static void foldBlendTargets( Hasher& hasher, const BlendTargetState ( &arrTarget )[kMaxColorAttachments] ) noexcept
            {
                for ( const BlendTargetState& target : arrTarget )
                {
                    hasher.add( target._sourceColor ).add( target._destinationColor ).add( target._colorOp ).add( target._sourceAlpha ).add( target._destinationAlpha ).add( target._alphaOp );
                    hasher.add( target._colorWriteMask ).add( static_cast<uint8>( target._bEnableBlend ) );
                }
            }
        };
        static_assert( sizeof( FixedRenderState ) == RenderStateInternal::kFoldedFixedStateBytes, "a FixedRenderState field changed - fold it in RenderStateInternal::foldFixedExceptFloat" );
        static_assert( sizeof( BlendTargetState ) == RenderStateInternal::kFoldedBlendTargetBytes, "a BlendTargetState field changed - fold it in RenderStateInternal::foldBlendTargets" );
        static_assert( sizeof( RenderStateOverride ) == sizeof( FixedRenderState ) * 2 + sizeof( BlendTargetState ) * kMaxColorAttachments + RenderStateInternal::kFoldedOverrideTailBytes,
                       "a RenderStateOverride field changed - fold it in RenderStateOverride::computeHash" );
    } // namespace

    BlendTargetState::BlendTargetState() noexcept
        : _sourceColor{ BlendFactor::One }
        , _destinationColor{ BlendFactor::Zero }
        , _colorOp{ BlendOp::Add }
        , _sourceAlpha{ BlendFactor::One }
        , _destinationAlpha{ BlendFactor::Zero }
        , _alphaOp{ BlendOp::Add }
        , _colorWriteMask{ ColorWriteMask::RGBA }
        , _bEnableBlend{ SW_FALSE }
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
            return "an alpha blend factor cannot be a color factor (SrcColor, InvSrcColor, DstColor, InvDstColor)";
        return nullptr;
    }

    FixedRenderState::FixedRenderState() noexcept
        : _depthBias{ 0 }
        , _slopeScaledDepthBias{ 0.0f }
        , _cullMode{ CullMode::Back }
        , _fillMode{ FillMode::Solid }
        , _frontFace{ FrontFace::Clockwise }
        , _depthCompare{ CompareOp::LessEqual }
        , _bEnableDepthTest{ SW_TRUE }
        , _bEnableDepthWrite{ SW_TRUE }
        , _bEnableDepthClip{ SW_TRUE }
        , _bEnableStencil{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _stencilRef{ 0 }
        , _stencilReadMask{ 0xFF }
        , _stencilWriteMask{ 0xFF }
        , _stencilFrontFail{ StencilOp::Keep }
        , _stencilFrontDepthFail{ StencilOp::Keep }
        , _stencilFrontPass{ StencilOp::Keep }
        , _stencilFrontCompare{ CompareOp::Always }
        , _stencilBackFail{ StencilOp::Keep }
        , _stencilBackDepthFail{ StencilOp::Keep }
        , _stencilBackPass{ StencilOp::Keep }
        , _stencilBackCompare{ CompareOp::Always }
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
        RenderStateInternal::foldFixedExceptFloat( hasher, *this );
        hasher.add( _slopeScaledDepthBias );
        RenderStateInternal::foldBlendTargets( hasher, _arrBlendTarget );
        return hasher.finish();
    }

    void RenderState::setAllBlendTargets( const BlendTargetState& target ) noexcept
    {
        for ( BlendTargetState& entry : _arrBlendTarget )
        {
            entry = target;
        }
    }

    bool RenderState::isAnyBlendEnabled() const noexcept
    {
        for ( const BlendTargetState& entry : _arrBlendTarget )
        {
            if ( entry._bEnableBlend != SW_FALSE )
                return true;
        }
        return false;
    }

    RenderStateOverride::RenderStateOverride() noexcept
        : _values{ makeFilledState( 0 ) }
        , _mask{ makeFilledState( 0 ) }
        , _arrBlendTarget{}
        , _blendTargetCount{ 0 }
        , _arrReserved{ 0, 0, 0 }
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

    OpaqueDrawBand RenderStateOverride::classifyOpaqueDrawBand() const noexcept
    {
        // 보통 불투명 패스(기본 상태: 깊이 테스트 · 쓰기, LessEqual, 블렌드 끔) 위에 덮은 결과로 본다. 덮지 않은 칸은 보통 값이라 띠를 바꾸지 않는다.
        const RenderState state = applyTo( RenderState{}, Scope::FixedAndBlend );
        // 색: 모든 타깃이 RGB 를 다 덮어쓰면(알파만 빼는 것은 덮어쓰기다) 순서와 상관없다. 아무 채널도 쓰지 않는 타깃은 깊이 · 스텐실만 남기는 가리개다.
        bool bReadsTarget = false;
        for ( const BlendTargetState& target : state._arrBlendTarget )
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
        OpaqueDrawBand band = OpaqueDrawBand::Ordinary;
        if ( bReadsTarget || bStencilReads )
            band = OpaqueDrawBand::ReadsTarget;
        else if ( bStencilWrites )
            band = OpaqueDrawBand::StencilWrite;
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
            static_cast<FixedRenderState&>( merged ) = passState;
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
                merged._arrBlendTarget[targetIndex] = _arrBlendTarget[_blendTargetCount == 1 ? 0u : ( targetIndex < _blendTargetCount ? targetIndex : _blendTargetCount - 1u )];
            }
        }
        return merged;
    }

    uint64 RenderStateOverride::computeHash() const noexcept
    {
        // 쓰지 않는 블렌드 칸은 기본값이라(읽을 때 그 칸만 채운다) 모두 접어도 같은 값은 같은 해시다.
        Hasher hasher;
        RenderStateInternal::foldFixedExceptFloat( hasher, _values );
        hasher.add( _values._slopeScaledDepthBias );
        RenderStateInternal::foldFixedExceptFloat( hasher, _mask );
        uint32 slopeMaskBits{}; // 마스크의 실수 칸은 비트 마스크라 -0 · NaN 으로 맞추면 다른 마스크가 겹친다
        Memory::copy( &slopeMaskBits, &_mask._slopeScaledDepthBias, sizeof( slopeMaskBits ) );
        hasher.add( slopeMaskBits );
        RenderStateInternal::foldBlendTargets( hasher, _arrBlendTarget );
        return hasher.add( _blendTargetCount ).finish();
    }
} // namespace sw
