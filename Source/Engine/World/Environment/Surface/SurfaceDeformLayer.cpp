#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"

#include "shared/surface/surface_deform_math.hlsli"
#include "shared/surface/surface_deform_params.h"

namespace sw
{
    using shadermath::SurfaceDeformMath;

    namespace
    {
        struct SurfaceDeformLayerInternal
        {
            static constexpr int32  kTileSize       = static_cast<int32>( SW_SURFACE_TILE_SIZE );
            static constexpr uint32 kTileTexelCount = SW_SURFACE_TILE_SIZE * SW_SURFACE_TILE_SIZE;
            static constexpr uint32 kTileFloatCount = kTileTexelCount * SW_SURFACE_TEXEL_FLOATS;
            /// @brief 물결 높이 벌의 수입니다(이번 걸음 · 지난 걸음).
            static constexpr uint32 kRippleBankCount = 2;
            /// @brief 물결이 이보다 낮아지면 보이지 않습니다(m).
            static constexpr float32 kVisibleRippleHeight = 5.0e-4f;
            /// @brief 한 프레임에 걷는 고정 시간의 상한입니다. 긴 멈춤 뒤에 몰아 걷지 않는다.
            static constexpr uint32 kMaxTicksPerFrame = 8;
            /// @brief 그리지 않는 동안 밀린 물결을 따라잡는 틱의 상한입니다(10 초). 그보다 오래된 물결은 기본 잦아듦으로 이미 보이지 않는다.
            static constexpr uint64 kMaxCatchUpTicks = 600;
            /// @brief 줄에 남겨 두는 프레임 수입니다. 렌더 스레드가 밀리는 프레임 수보다 많으면 된다.
            static constexpr size_t kMaxQueuedFrames = 8;
            /// @brief 칸 번호의 한계입니다. 멀리 간 좌표가 정수 범위를 넘지 않게 자른다.
            static constexpr int32 kMaxCell = 1 << 30;

            static int32 toCell( float64 cellUnits ) { return MathUtil::floorToIntClamped<int32>( cellUnits, -kMaxCell, kMaxCell ); }
            static int32 toTile( int32 cell ) { return static_cast<int32>( MathUtil::floorDivide( cell, kTileSize ) ); }
            /** @brief 칸 번호 @p cell 을 한 변 @p resolution 의 원환에 감은 자리입니다(음수도 0 이상). */
            static uint32 wrapCell( int32 cell, int32 resolution ) { return static_cast<uint32>( cell - static_cast<int32>( MathUtil::floorDivide( cell, resolution ) ) * resolution ); }

            /** @brief @p amount 가 @p speed(1/s)로 0 이 될 때까지의 시간(s)입니다. 속도가 0 이면 끝나지 않는다. */
            static float64 computeLifetime( float32 amount, float32 speed )
            {
                return speed > 0.0f ? static_cast<float64>( MathUtil::max( amount, 0.0f ) ) / static_cast<float64>( speed ) : MathUtil::kMaxFloat64;
            }

            /** @brief 깊이 @p depth(m)로 누른 물결이 보이지 않게 될 때까지의 틱 수입니다. @p damping(1/s)이 0 이면 끝나지 않는다. */
            static uint64 computeCalmTickCount( float32 depth, float32 damping )
            {
                if ( damping <= 0.0f )
                    return MathUtil::kMaxUInt64;
                const float32 seconds = MathUtil::max( MathUtil::log( depth / kVisibleRippleHeight ), 0.0f ) * 2.0f / damping;
                return static_cast<uint64>( MathUtil::ceil( seconds / constant::time::kDefaultFixedStepSeconds ) ) + 1;
            }

            /** @brief 번호가 @p frameSerial 이하인 앞쪽 원소를 @p inoutListQueued 에서 @p outList 로 옮깁니다(줄은 번호 순서다). */
            template <typename TEntry>
            static void takeQueued( vector<TEntry>& inoutListQueued, uint64 frameSerial, vector<TEntry>& outList )
            {
                size_t takenCount = 0;
                while ( takenCount < inoutListQueued.size() && inoutListQueued[takenCount]._serial <= frameSerial )
                {
                    ++takenCount;
                }
                const auto takenEnd = inoutListQueued.begin() + static_cast<ptrdiff_t>( takenCount );
                outList.assign( inoutListQueued.begin(), takenEnd );
                inoutListQueued.erase( inoutListQueued.begin(), takenEnd );
            }
        };
        using Layer = SurfaceDeformLayerInternal;

        // 도장 모양 열거의 값이 곧 셰이더의 자국 종류다.
        static_assert( static_cast<uint32>( SurfaceStampShape::Print ) == SW_SURFACE_MARK_PRINT && static_cast<uint32>( SurfaceStampShape::Trail ) == SW_SURFACE_MARK_TRAIL &&
                           static_cast<uint32>( SurfaceStampShape::Funnel ) == SW_SURFACE_MARK_FUNNEL && static_cast<uint32>( SurfaceStampShape::Count ) == SW_SURFACE_MARK_WET,
                       "SurfaceStampShape 의 값과 surface_deform_params.h 의 SW_SURFACE_MARK_* 가 다르다" );
    } // namespace

    SurfaceDeformLayer::SurfaceDeformLayer( const Desc& desc, const float2& center )
        : _desc{ desc }
        , _texelSize{ desc._extent / static_cast<float32>( desc._resolution ) }
        , _windowTileSpan{ MathUtil::divideAndRoundUp( desc._resolution - 1u, SW_SURFACE_TILE_SIZE ) + 1u }
        , _storedTileMax{ desc._storeByteBudget / ( Layer::kTileFloatCount * static_cast<uint32>( sizeof( float32 ) ) ) }
        , _next{}
        , _rippleRemainder{ 0.0f }
        , _mutex{}
        , _listQueuedMark{}
        , _listQueuedPress{}
        , _listQueuedFrame{}
        , _frame{}
        , _listTile{}
        , _listFreeSlot{}
        , _mapTileSlot{}
        , _listMark{}
        , _listPress{}
        , _listTileMark{}
        , _listRippleBatch{}
        , _listTileJob{}
        , _listJobElement{}
        , _state{}
        , _jobs{}
        , _output{}
        , _pDevice{ nullptr }
        , _constants{}
        , _rippleTick{ 0 }
        , _rippleWave{ 0 }
        , _stepsPerTick{ 0 }
        , _bPlanned{ SW_FALSE }
        , _bHasState{ SW_FALSE }
        , _bRippleLive{ SW_FALSE }
    {
        const float32 stepCount = SurfaceDeformMath::computeRippleStepCount( _texelSize, desc._rippleSpeed, constant::time::kDefaultFixedStepSeconds );
        SW_ASSERT( stepCount <= shadermath::kSurfaceRippleMaxStepCount ); // 표가 읽을 때 걸렀다(`SurfaceTypeCatalog::postLoad`)
        _stepsPerTick = static_cast<uint32>( stepCount );
        if ( _stepsPerTick > 0 )
        {
            const float32 stepSeconds = constant::time::kDefaultFixedStepSeconds / stepCount;
            _constants._neighborScale = SurfaceDeformMath::computeRippleNeighborScale( _texelSize, desc._rippleSpeed, desc._rippleDamping, stepSeconds );
            _constants._previousScale = SurfaceDeformMath::computeRipplePreviousScale( desc._rippleDamping, stepSeconds );
            _constants._keepScale     = SurfaceDeformMath::computeRippleKeepScale( _constants._neighborScale, desc._rippleDamping, stepSeconds );
        }
        const uint32 slotCount = _windowTileSpan * _windowTileSpan + _storedTileMax;
        _constants._resolution = desc._resolution;
        _constants._texelSize  = _texelSize;
        _constants._depthRange = desc._depthRange;
        _constants._rippleBase = slotCount * Layer::kTileFloatCount;
        _listTile.resize( slotCount );
        resetState( nullptr );
        moveWindow( center );
    }

    SurfaceDeformLayer::~SurfaceDeformLayer()
    {
        // 마지막 참조는 게임 스레드에서도 사라진다 — 핸들은 든 프레임이 끝난 뒤에 내려간다(`IRHIDevice::releaseHandle`).
        resetState( _pDevice );
    }

    // ------------------------------------------------------------------------------
    // 1) 게임 스레드
    // ------------------------------------------------------------------------------
    SurfaceDeformLayer::Mark SurfaceDeformLayer::makeMark( const StampCommand& command ) const
    {
        const SurfaceStampDef& def = command._def;
        Mark                   mark;
        mark._centerX    = static_cast<float64>( command._center._x ) - _next._offsetX;
        mark._centerZ    = static_cast<float64>( command._center._y ) - _next._offsetZ;
        mark._time       = _next._clock;
        mark._expireTime = _next._clock + Layer::computeLifetime( MathUtil::max( def._depth, def._rimHeight ), def._fillSpeed );
        mark._forward    = OrientationUtil::computeForwardXZ( command._yaw );
        mark._size       = float2{ def._size._x, command._length > 0.0f ? command._length : def._size._y };
        mark._reach      = def.computeInfluenceRadius( command._length );
        mark._amount     = def._depth;
        mark._rimHeight  = def._rimHeight;
        mark._rimWidth   = def._rimWidth;
        mark._fadeSpeed  = def._fillSpeed;
        mark._phase      = command._phase;
        mark._armCount   = static_cast<float32>( def._armCount );
        mark._type       = static_cast<uint32>( def._shape );
        return mark;
    }

    void SurfaceDeformLayer::queueMark( Mark&& mark )
    {
        mark._serial = _next._serial + 1;
        scoped_lock<mutex> lock{ _mutex };
        _listQueuedMark.push_back( std::move( mark ) );
    }

    void SurfaceDeformLayer::stamp( const StampCommand& command )
    {
        queueMark( makeMark( command ) );
    }

    bool SurfaceDeformLayer::printWet( const float2& center, float32 yaw, const float2& size, float32 wetness, float32 drySpeed )
    {
        const float32 amount      = MathUtil::saturate( wetness );
        const bool    bEmptyShape = size._x <= 0.0f || size._y <= 0.0f;
        if ( amount <= 0.0f || bEmptyShape )
            return false;
        Mark mark;
        mark._centerX    = static_cast<float64>( center._x ) - _next._offsetX;
        mark._centerZ    = static_cast<float64>( center._y ) - _next._offsetZ;
        mark._time       = _next._clock;
        mark._expireTime = _next._clock + Layer::computeLifetime( amount, drySpeed );
        mark._forward    = OrientationUtil::computeForwardXZ( yaw );
        mark._size       = size;
        mark._reach      = MathUtil::max( size._x, size._y ) * 0.5f;
        mark._amount     = amount;
        mark._fadeSpeed  = drySpeed;
        mark._type       = SW_SURFACE_MARK_WET;
        queueMark( std::move( mark ) );
        return true;
    }

    bool SurfaceDeformLayer::pressRipple( const SurfaceRippleDef& def, const float2& center )
    {
        const bool bEmptyRipple = def.isSet() == false || def._radius <= 0.0f;
        if ( _stepsPerTick == 0 || bEmptyRipple )
            return false;
        RipplePress press;
        press._centerX = static_cast<float64>( center._x ) - _next._offsetX;
        press._centerZ = static_cast<float64>( center._y ) - _next._offsetZ;
        // 가장자리 한 줄은 늘 잔잔하다 — 안쪽 칸에 닿지 않는 물결은 아무것도 누르지 않는다.
        const int32 lastInner = static_cast<int32>( _desc._resolution ) - 2;
        const int32 minX      = Layer::toCell( ( press._centerX - def._radius ) / _texelSize ) - _next._cellX;
        const int32 maxX      = Layer::toCell( ( press._centerX + def._radius ) / _texelSize ) - _next._cellX;
        const int32 minZ      = Layer::toCell( ( press._centerZ - def._radius ) / _texelSize ) - _next._cellZ;
        const int32 maxZ      = Layer::toCell( ( press._centerZ + def._radius ) / _texelSize ) - _next._cellZ;
        const bool  bInX      = maxX >= 1 && minX <= lastInner;
        const bool  bInZ      = maxZ >= 1 && minZ <= lastInner;
        if ( bInX == false || bInZ == false )
            return false;
        if ( _next.isRippleActive() == false )
        {
            ++_next._rippleWave;
            _rippleRemainder = 0.0f;
        }
        const uint64 calmTickCount = Layer::computeCalmTickCount( def._depth, _desc._rippleDamping );
        const uint64 calmTick      = calmTickCount < MathUtil::kMaxUInt64 ? _next._rippleTick + calmTickCount : calmTickCount;
        _next._calmTick            = MathUtil::max( _next._calmTick, calmTick );
        press._serial              = _next._serial + 1;
        press._tick                = _next._rippleTick;
        press._radius              = def._radius;
        press._depth               = def._depth;
        press._wave                = _next._rippleWave;
        scoped_lock<mutex> lock{ _mutex };
        _listQueuedPress.push_back( press );
        return true;
    }

    float2 SurfaceDeformLayer::getWindowCenter() const
    {
        const float64 halfExtent = static_cast<float64>( _desc._extent ) * 0.5;
        return float2{ static_cast<float32>( static_cast<float64>( _next._cellX ) * _texelSize + _next._offsetX + halfExtent ),
                       static_cast<float32>( static_cast<float64>( _next._cellZ ) * _texelSize + _next._offsetZ + halfExtent ) };
    }

    void SurfaceDeformLayer::moveWindow( const float2& center )
    {
        const int32 halfResolution = static_cast<int32>( _desc._resolution / 2u );
        _next._cellX               = Layer::toCell( ( static_cast<float64>( center._x ) - _next._offsetX ) / _texelSize ) - halfResolution;
        _next._cellZ               = Layer::toCell( ( static_cast<float64>( center._y ) - _next._offsetZ ) / _texelSize ) - halfResolution;
    }

    void SurfaceDeformLayer::applyWorldOffset( float32 deltaX, float32 deltaZ )
    {
        _next._offsetX += static_cast<float64>( deltaX );
        _next._offsetZ += static_cast<float64>( deltaZ );
    }

    uint64 SurfaceDeformLayer::publishFrame( float32 deltaTime, span<const StampCommand> listHeld )
    {
        const float32 seconds = MathUtil::max( deltaTime, 0.0f );
        ++_next._serial;
        _next._clock += static_cast<float64>( seconds );
        if ( _next.isRippleActive() )
        {
            const float32 tickSeconds = constant::time::kDefaultFixedStepSeconds;
            uint32        tickCount   = 0;
            _rippleRemainder += seconds;
            while ( _rippleRemainder >= tickSeconds && tickCount < Layer::kMaxTicksPerFrame )
            {
                _rippleRemainder -= tickSeconds;
                ++tickCount;
            }
            _rippleRemainder = MathUtil::min( _rippleRemainder, tickSeconds );
            _next._rippleTick += tickCount;
        }
        FrameRecord record = _next;
        record._listHeld.reserve( listHeld.size() );
        for ( const StampCommand& held : listHeld )
        {
            record._listHeld.push_back( makeMark( held ) );
        }

        const float64      clock      = _next._clock;
        const uint64       rippleTick = _next._rippleTick;
        const uint64       calmTick   = _next._calmTick;
        scoped_lock<mutex> lock{ _mutex };
        // 그리지 않고 도는 씬(헤드리스)에서 줄이 자라지 않게, 이미 사라진 자국은 게시할 때 버린다.
        VectorUtil::removeIf( _listQueuedMark, [clock]( const Mark& mark )
        { return mark._expireTime <= clock; } );
        if ( rippleTick >= calmTick )
            _listQueuedPress.clear();
        if ( _listQueuedFrame.size() >= Layer::kMaxQueuedFrames )
            _listQueuedFrame.erase( _listQueuedFrame.begin() );
        _listQueuedFrame.push_back( std::move( record ) );
        return _next._serial;
    }

    // ------------------------------------------------------------------------------
    // 2) 렌더 스레드 — 풀 것 정하기
    // ------------------------------------------------------------------------------
    bool SurfaceDeformLayer::takeInputs( uint64 frameSerial )
    {
        vector<FrameRecord> listFrame;
        scoped_lock<mutex>  lock{ _mutex };
        Layer::takeQueued( _listQueuedFrame, frameSerial, listFrame );
        if ( listFrame.empty() )
            return false;
        _frame = std::move( listFrame.back() );
        Layer::takeQueued( _listQueuedMark, frameSerial, _listMark );
        Layer::takeQueued( _listQueuedPress, frameSerial, _listPress );
        return true;
    }

    void SurfaceDeformLayer::beginFrame( uint64 frameSerial, bool bSupported )
    {
        if ( _bPlanned == SW_TRUE )
            return;
        const int32 previousCellX = _frame._cellX;
        const int32 previousCellZ = _frame._cellZ;
        if ( takeInputs( frameSerial ) == false || bSupported == false )
            return;
        for ( const Mark& held : _frame._listHeld )
        {
            _listMark.push_back( held );
        }
        const bool bWindowMoved     = _bHasState == SW_FALSE || _frame._cellX != previousCellX || _frame._cellZ != previousCellZ;
        const bool bWasRippleActive = _bRippleLive == SW_TRUE;
        _constants._shiftX          = _frame._cellX - previousCellX;
        _constants._shiftZ          = _frame._cellZ - previousCellZ;
        planRipple();
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listTile.size() ); ++slot )
        {
            Tile& tile = _listTile[slot];
            if ( tile._bUsed && isInWindow( tile._tileX, tile._tileZ ) )
                tile._lastWindowSerial = _frame._serial;
        }
        trimStoredTiles();
        collectTileMarks();
        planTiles( bWindowMoved || bWasRippleActive || _bRippleLive == SW_TRUE );
        if ( _listTileJob.empty() && _listRippleBatch.empty() )
            return;
        writeJobs();
        _bPlanned = SW_TRUE;
    }

    void SurfaceDeformLayer::planRipple()
    {
        _listRippleBatch.clear();
        const bool bWasLive  = _bRippleLive == SW_TRUE && _rippleWave == _frame._rippleWave;
        _bRippleLive         = _frame.isRippleActive() ? SW_TRUE : SW_FALSE;
        _constants._rippleOn = _bRippleLive;
        if ( _bRippleLive == SW_FALSE )
        {
            _listPress.clear();
            return;
        }
        // 잔잔해졌다가 다시 일어난 물결의 앞 물결은 이미 사라졌다.
        const uint32 wave = _frame._rippleWave;
        VectorUtil::removeIf( _listPress, [wave]( const RipplePress& press )
        { return press._wave != wave; } );

        const uint64 endTick   = _frame._rippleTick;
        const uint64 firstTick = endTick > Layer::kMaxCatchUpTicks ? endTick - Layer::kMaxCatchUpTicks : 0;
        const uint64 calmStart = _listPress.empty() ? endTick : _listPress.front()._tick; // 잔잔한 수면은 처음 누른 틱부터 걷는다
        const uint64 startTick = bWasLive ? _rippleTick : calmStart;
        uint64       tick      = MathUtil::min( MathUtil::max( startTick, firstTick ), endTick );
        size_t       press     = 0;
        RippleBatch  batch;
        batch._bReset = bWasLive == false;
        batch._shiftX = bWasLive ? _constants._shiftX : 0;
        batch._shiftZ = bWasLive ? _constants._shiftZ : 0;
        while ( true )
        {
            batch._pressBegin          = static_cast<uint32>( press );
            const uint64 lastPressTick = tick < endTick ? tick : MathUtil::kMaxUInt64; // 끝에 닿으면 남은 것을 모두 누른다
            while ( press < _listPress.size() && _listPress[press]._tick <= lastPressTick )
            {
                ++press;
            }
            batch._pressCount     = static_cast<uint32>( press ) - batch._pressBegin;
            batch._bPrepares      = batch._pressCount > 0 || batch._bReset || batch._shiftX != 0 || batch._shiftZ != 0;
            const uint64 nextTick = press < _listPress.size() ? MathUtil::min( _listPress[press]._tick, endTick ) : endTick;
            batch._stepCount      = static_cast<uint32>( nextTick - tick ) * _stepsPerTick;
            if ( batch._bPrepares || batch._stepCount > 0 )
                _listRippleBatch.push_back( batch );
            if ( press >= _listPress.size() && nextTick >= endTick )
                break;
            tick  = nextTick;
            batch = RippleBatch{};
        }
        _rippleTick = endTick;
        _rippleWave = wave;
    }

    bool SurfaceDeformLayer::isInWindow( int32 tileX, int32 tileZ ) const
    {
        const int32 lastCell = static_cast<int32>( _desc._resolution ) - 1;
        const bool  bInX     = Layer::toTile( _frame._cellX ) <= tileX && tileX <= Layer::toTile( _frame._cellX + lastCell );
        const bool  bInZ     = Layer::toTile( _frame._cellZ ) <= tileZ && tileZ <= Layer::toTile( _frame._cellZ + lastCell );
        return bInX && bInZ;
    }

    optional<uint32> SurfaceDeformLayer::acquireTile( int32 tileX, int32 tileZ, float64 time )
    {
        const uint64 key   = MathUtil::packInt32Pair( tileX, tileZ );
        const auto   found = _mapTileSlot.find( key );
        if ( found != _mapTileSlot.end() )
            return found->second;
        if ( isInWindow( tileX, tileZ ) == false )
            return nullopt;
        SW_ASSERT( _listFreeSlot.empty() == false ); // 창의 타일 수 + 예산이 풀의 크기이고, 예산을 넘는 타일은 앞에서 버렸다
        const uint32 slot = _listFreeSlot.back();
        _listFreeSlot.pop_back();
        Tile& tile             = _listTile[slot];
        tile                   = Tile{};
        tile._stateTime        = time;
        tile._lastWindowSerial = _frame._serial;
        tile._tileX            = tileX;
        tile._tileZ            = tileZ;
        tile._bUsed            = true;
        tile._bFresh           = true;
        _mapTileSlot.emplace( key, slot );
        return slot;
    }

    void SurfaceDeformLayer::releaseTile( uint32 slot )
    {
        Tile& tile = _listTile[slot];
        _mapTileSlot.erase( MathUtil::packInt32Pair( tile._tileX, tile._tileZ ) );
        tile = Tile{};
        _listFreeSlot.push_back( slot );
    }

    void SurfaceDeformLayer::trimStoredTiles()
    {
        vector<uint32> listStoredSlot;
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listTile.size() ); ++slot )
        {
            const Tile& tile = _listTile[slot];
            if ( tile._bUsed && tile._lastWindowSerial != _frame._serial )
                listStoredSlot.push_back( slot );
        }
        if ( listStoredSlot.size() <= _storedTileMax )
            return;
        VectorUtil::sort( listStoredSlot, [this]( uint32 left, uint32 right )
        { return _listTile[left]._lastWindowSerial != _listTile[right]._lastWindowSerial ? _listTile[left]._lastWindowSerial < _listTile[right]._lastWindowSerial : left < right; } );
        const size_t dropCount = listStoredSlot.size() - _storedTileMax;
        for ( size_t index = 0; index < dropCount; ++index )
        {
            releaseTile( listStoredSlot[index] );
        }
    }

    void SurfaceDeformLayer::collectTileMarks()
    {
        _listTileMark.clear();
        for ( uint32 markIndex = 0; markIndex < static_cast<uint32>( _listMark.size() ); ++markIndex )
        {
            const Mark& mark = _listMark[markIndex];
            if ( mark._expireTime <= _frame._clock )
                continue;
            const int32 minTileX = Layer::toTile( Layer::toCell( ( mark._centerX - mark._reach ) / _texelSize ) );
            const int32 maxTileX = Layer::toTile( Layer::toCell( ( mark._centerX + mark._reach ) / _texelSize ) );
            const int32 minTileZ = Layer::toTile( Layer::toCell( ( mark._centerZ - mark._reach ) / _texelSize ) );
            const int32 maxTileZ = Layer::toTile( Layer::toCell( ( mark._centerZ + mark._reach ) / _texelSize ) );
            for ( int32 tileZ = minTileZ; tileZ <= maxTileZ; ++tileZ )
            {
                for ( int32 tileX = minTileX; tileX <= maxTileX; ++tileX )
                {
                    const optional<uint32> slot = acquireTile( tileX, tileZ, mark._time );
                    if ( slot.has_value() == false )
                        continue;
                    Tile& tile       = _listTile[*slot];
                    tile._expireTime = MathUtil::max( tile._expireTime, mark._expireTime );
                    _listTileMark.push_back( ( static_cast<uint64>( *slot ) << 32 ) | markIndex );
                }
            }
        }
        VectorUtil::sort( _listTileMark );
    }

    void SurfaceDeformLayer::planTiles( bool bWholeWindow )
    {
        _listTileJob.clear();
        size_t tileMark = 0;
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listTile.size() ); ++slot )
        {
            const Tile& tile = _listTile[slot];
            if ( tile._bUsed == false )
                continue;
            TileJob job;
            job._tileX     = tile._tileX;
            job._tileZ     = tile._tileZ;
            job._slot      = slot;
            job._markBegin = static_cast<uint32>( tileMark );
            while ( tileMark < _listTileMark.size() && static_cast<uint32>( _listTileMark[tileMark] >> 32 ) == slot )
            {
                ++tileMark;
            }
            job._markCount         = static_cast<uint32>( tileMark ) - job._markBegin;
            const bool bInWindow   = tile._lastWindowSerial == _frame._serial;
            const bool bTimePassed = tile._stateTime < _frame._clock;
            const bool bVisibleJob = bInWindow && ( bTimePassed || bWholeWindow );
            const bool bExpired    = tile._expireTime <= _frame._clock;
            const bool bNeedsClear = bExpired && bInWindow && bWholeWindow == false; // 창 전체를 쓰면 아래에서 빈 타일로 함께 쓴다
            if ( bExpired )
            {
                releaseTile( slot );
                job._slot = kNoSlot;
            }
            const bool bSimulated = bExpired == false && ( bVisibleJob || job._markCount > 0 );
            if ( bNeedsClear || bSimulated )
                _listTileJob.push_back( job );
        }
        if ( bWholeWindow == false )
            return;
        const int32 lastCell = static_cast<int32>( _desc._resolution ) - 1;
        for ( int32 tileZ = Layer::toTile( _frame._cellZ ); tileZ <= Layer::toTile( _frame._cellZ + lastCell ); ++tileZ )
        {
            for ( int32 tileX = Layer::toTile( _frame._cellX ); tileX <= Layer::toTile( _frame._cellX + lastCell ); ++tileX )
            {
                if ( ContainerUtil::contains( _mapTileSlot, MathUtil::packInt32Pair( tileX, tileZ ) ) )
                    continue;
                TileJob job;
                job._tileX = tileX;
                job._tileZ = tileZ;
                job._slot  = kNoSlot;
                _listTileJob.push_back( job );
            }
        }
    }

    void SurfaceDeformLayer::writeJobs()
    {
        // 셰이더(surface_deform_simulate.hlsl)가 읽는 차례다: 타일마다 원소 둘 → 타일 차례로 자국마다 넷 → 누를 물결마다 하나.
        const float64 windowMinX = static_cast<float64>( _frame._cellX ) * _texelSize;
        const float64 windowMinZ = static_cast<float64>( _frame._cellZ ) * _texelSize;
        uint32        markBase   = static_cast<uint32>( _listTileJob.size() ) * SW_SURFACE_JOB_TILE_ELEMENTS;
        _listJobElement.clear();
        for ( const TileJob& job : _listTileJob )
        {
            const int32 firstCellX = job._tileX * Layer::kTileSize - _frame._cellX;
            const int32 firstCellZ = job._tileZ * Layer::kTileSize - _frame._cellZ;
            float32     slot       = -1.0f;
            float32     fresh      = 0.0f;
            float32     elapsed    = 0.0f;
            if ( job._slot != kNoSlot )
            {
                Tile& tile      = _listTile[job._slot];
                slot            = static_cast<float32>( job._slot );
                fresh           = tile._bFresh ? 1.0f : 0.0f;
                elapsed         = static_cast<float32>( _frame._clock - tile._stateTime );
                tile._stateTime = _frame._clock;
                tile._bFresh    = false;
            }
            _listJobElement.push_back( float4{ static_cast<float32>( firstCellX ), static_cast<float32>( firstCellZ ), slot, fresh } );
            _listJobElement.push_back( float4{ elapsed, static_cast<float32>( markBase ), static_cast<float32>( job._markCount ), 0.0f } );
            markBase += job._markCount * SW_SURFACE_JOB_MARK_ELEMENTS;
        }
        for ( const TileJob& job : _listTileJob )
        {
            for ( uint32 index = 0; index < job._markCount; ++index )
            {
                const Mark& mark = _listMark[static_cast<uint32>( _listTileMark[job._markBegin + index] )];
                _listJobElement.push_back( float4{ static_cast<float32>( mark._centerX - windowMinX ), static_cast<float32>( mark._centerZ - windowMinZ ), mark._forward._x, mark._forward._y } );
                _listJobElement.push_back( float4{ mark._size._x, mark._size._y, mark._amount, mark._rimHeight } );
                _listJobElement.push_back( float4{ mark._rimWidth, mark._fadeSpeed, mark._phase, mark._armCount } );
                _listJobElement.push_back( float4{ static_cast<float32>( mark._type ), static_cast<float32>( _frame._clock - mark._time ), 0.0f, 0.0f } );
            }
        }
        _constants._pressBegin = static_cast<uint32>( _listJobElement.size() );
        for ( const RipplePress& press : _listPress )
        {
            _listJobElement.push_back( float4{ static_cast<float32>( ( press._centerX - windowMinX ) / _texelSize ), static_cast<float32>( ( press._centerZ - windowMinZ ) / _texelSize ),
                                               press._radius / _texelSize, press._depth } );
        }
        if ( _listJobElement.empty() )
            _listJobElement.push_back( float4{} ); // 물결 걸음만 있는 프레임 — 빈 버퍼는 만들지 못한다
        const int32 resolution = static_cast<int32>( _desc._resolution );
        _constants._ringX      = Layer::wrapCell( _frame._cellX, resolution );
        _constants._ringZ      = Layer::wrapCell( _frame._cellZ, resolution );
    }

    // ------------------------------------------------------------------------------
    // 3) 렌더 스레드 — 올리기 · 디스패치
    // ------------------------------------------------------------------------------
    bool SurfaceDeformLayer::ensureBuffers( IRHIDevice& device )
    {
        constexpr uint32 kFloatStride = static_cast<uint32>( sizeof( float32 ) );
        constexpr uint32 kJobStride   = static_cast<uint32>( sizeof( float4 ) );
        const uint32     stateCount   = _constants._rippleBase + _desc._resolution * _desc._resolution * Layer::kRippleBankCount;
        // 시작 내용을 올리지 않는다 — 새 타일(`Tile::_bFresh`)과 새 물결(`RippleBatch::_bReset`)은 상태를 읽지 않고 0 에서 시작한다.
        const bool     bBuffersReady = _state.ensureCapacity( &device, kFloatStride, stateCount, kRHIStructuredReadWriteUsage, false, true, nullptr ) &&
                                       _jobs.ensureCapacity( &device, kJobStride, static_cast<uint32>( _listJobElement.size() ), kRHIStructuredReadUsage, true, false, nullptr );
        RHITextureDesc outputDesc{};
        outputDesc._width              = _desc._resolution;
        outputDesc._height             = _desc._resolution;
        outputDesc._format             = RHIFormat::R8G8B8A8_UNORM;
        outputDesc._bIsShaderResource  = SW_TRUE;
        outputDesc._bIsUnorderedAccess = SW_TRUE;
        return bBuffersReady && _output.ensure( device, outputDesc, "SurfaceDeform" ) != RHITextureEnsureResult::Failed;
    }

    void SurfaceDeformLayer::updateRHI( const RHIUploadPhase& phase )
    {
        if ( _bPlanned == SW_FALSE )
            return;
        IRHIDevice& device = phase.getDevice();
        SW_ASSERT( _pDevice == nullptr || _pDevice == &device ); // 장치가 바뀌면 옛 장치의 통보(`releaseRHI`)가 먼저 와 비운다
        _pDevice          = &device;
        const bool bReady = ensureBuffers( device ) && _jobs.upload( phase, _listJobElement.data(), static_cast<uint32>( _listJobElement.size() * sizeof( float4 ) ) ) == RHISubmitResult::Accepted;
        if ( bReady )
            return;
        SW_LOG_ERROR_ONCE_ID( "Surface.DeformResourceFailed", "표면 변형 층(%#x%#)의 버퍼 · 텍스처를 갖추지 못했다. 자국과 수면 물결을 그리지 않는다", _desc._resolution, _desc._resolution );
        resetState( _pDevice );
    }

    void SurfaceDeformLayer::simulate( IRHICommandList& cmd, const ComputePipeline& pipeline )
    {
        if ( _bPlanned == SW_FALSE || pipeline.isValid() == false )
            return;
        cmd.transitionBuffer( _jobs._buffer, RHIBufferState::ShaderResource );
        cmd.transitionBuffer( _state._buffer, RHIBufferState::UnorderedAccess );
        cmd.transitionTextureToUnorderedAccess( _output._texture );
        ComputeShaderParameters<SurfaceDeformSimulateShader> parameters;
        parameters._jobs  = _jobs._srv;
        parameters._state = _state._uav;
        if ( parameters.apply( cmd, pipeline ) )
        {
            constexpr uint32 kConstantCount = static_cast<uint32>( sizeof( _constants ) / sizeof( uint32 ) );
            const uint32     resolution     = _desc._resolution;
            _constants._outputIndex         = cmd.bindComputeRWTexture( SurfaceDeformSimulateShader::kOutputSlot, _output._uav );
            // shortcut: 물결은 일고 있는 동안 창 전체를 걷는다, 큰 창(칸 수 1024 제곱 이상)을 쓰면 일렁이는 타일만 걷게 한다.
            for ( const RippleBatch& batch : _listRippleBatch )
            {
                shadermath::SurfaceDeformRootConstants constants = _constants;
                constants._pressBegin += batch._pressBegin;
                constants._pressCount = batch._pressCount;
                constants._shiftX     = batch._shiftX;
                constants._shiftZ     = batch._shiftZ;
                constants._reset      = batch._bReset ? 1u : 0u;
                if ( batch._bPrepares )
                {
                    constants._mode = SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE;
                    cmd.setComputeRootConstants( kConstantCount, &constants, 0 );
                    cmd.dispatchThreads( resolution, resolution, 1 );
                    cmd.uavBarrier( _state._buffer );
                }
                constants._mode = SW_SURFACE_DEFORM_MODE_RIPPLE_STEP;
                for ( uint32 step = 0; step < batch._stepCount; ++step )
                {
                    constants._rippleHalf = _constants._rippleHalf;
                    cmd.setComputeRootConstants( kConstantCount, &constants, 0 );
                    cmd.dispatchThreads( resolution, resolution, 1 );
                    cmd.uavBarrier( _state._buffer );
                    _constants._rippleHalf = 1u - _constants._rippleHalf;
                }
            }
            if ( _listTileJob.empty() == false )
            {
                _constants._mode = SW_SURFACE_DEFORM_MODE_TILES;
                cmd.setComputeRootConstants( kConstantCount, &_constants, 0 );
                cmd.dispatchThreads( SW_SURFACE_TILE_SIZE, SW_SURFACE_TILE_SIZE, static_cast<uint32>( _listTileJob.size() ) );
            }
            _bPlanned  = SW_FALSE;
            _bHasState = SW_TRUE;
        }
        cmd.transitionBuffer( _state._buffer, RHIBufferState::ShaderResource );
        cmd.transitionTextureToShaderRead( _output._texture );
    }

    float4 SurfaceDeformLayer::makeShaderParams() const
    {
        if ( _bHasState == SW_FALSE )
            return float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        return float4{ static_cast<float32>( static_cast<float64>( _frame._cellX ) * _texelSize + _frame._offsetX ),
                       static_cast<float32>( static_cast<float64>( _frame._cellZ ) * _texelSize + _frame._offsetZ ), 1.0f / _desc._extent, _desc._depthRange };
    }

    void SurfaceDeformLayer::resetState( IRHIDevice* pDevice )
    {
        _state.release( pDevice );
        _jobs.release( pDevice );
        _output.release( pDevice );
        _pDevice = nullptr;
        _mapTileSlot.clear();
        _listFreeSlot.clear();
        _listRippleBatch.clear();
        _listTileJob.clear();
        // 앞 번호부터 쓰도록 뒤에서 채운다(빈 칸은 끝에서 꺼낸다).
        for ( uint32 slot = static_cast<uint32>( _listTile.size() ); slot > 0; --slot )
        {
            _listTile[slot - 1] = Tile{};
            _listFreeSlot.push_back( slot - 1 );
        }
        _bPlanned    = SW_FALSE;
        _bHasState   = SW_FALSE;
        _bRippleLive = SW_FALSE;
    }

    void SurfaceDeformLayer::releaseRHI( IRHIDevice* pDevice )
    {
        // 다른 장치의 통보면 내 것이 아니다.
        if ( pDevice != nullptr && _pDevice == pDevice )
            resetState( pDevice );
    }

    void SurfaceDeformLayer::clearRHI( IRHIDevice* pDevice )
    {
        // 장치가 이미 없다 — 핸들만 잊는다.
        if ( pDevice != nullptr && _pDevice == pDevice )
            resetState( nullptr );
    }
} // namespace sw
