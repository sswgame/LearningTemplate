#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Serialization/BitWriter.h"

namespace sw
{
    namespace
    {
        struct ControlIntentInternal
        {
            static constexpr int32 kAxisMaxStep  = 127;   ///< `ControlIntent::kAxisSteps` 의 정수 — 축 −1..1
            static constexpr int32 kYawMaxStep   = 31416; ///< π × `kAngleStepsPerRadian` 을 올림 — 요 −π..π
            static constexpr int32 kPitchMaxStep = 15708; ///< π/2 × `kAngleStepsPerRadian` 을 올림 — 피치 −π/2..π/2

            /** @brief 값을 0 중심 정수 칸으로 바꿉니다(가까운 칸, ±@p maxStep 에서 자름). `write` 와 `quantize` 가 같은 칸을 쓴다. */
            static int32 computeStep( float32 value, float32 stepsPerUnit, int32 maxStep )
            {
                // 실수에서 먼저 자른다 — 감도가 키운 축 · 감지 않고 쌓인 각을 반올림부터 하면 int32 밖 변환이라 정의되지 않은 동작이다.
                SW_ASSERT( MathUtil::isFinite( value ) );
                return MathUtil::roundToIntClamped<int32>( value * stepsPerUnit, -maxStep, maxStep );
            }

            static float32 computeValue( int32 step, float32 stepsPerUnit ) { return static_cast<float32>( step ) / stepsPerUnit; }

            static float32 quantizeValue( float32 value, float32 stepsPerUnit, int32 maxStep )
            {
                return computeValue( computeStep( value, stepsPerUnit, maxStep ), stepsPerUnit );
            }

            [[nodiscard]] static bool writeValue( BitWriter& writer, float32 value, float32 stepsPerUnit, int32 maxStep )
            {
                return writer.writeInt( computeStep( value, stepsPerUnit, maxStep ), -maxStep, maxStep );
            }

            /** @brief 칸 하나를 읽어 값으로 바꿉니다. 실패하면 @p outValue 는 그대로입니다. */
            [[nodiscard]] static bool readValue( BitReader& reader, float32 stepsPerUnit, int32 maxStep, float32& outValue )
            {
                int32 step{ 0 };
                step = reader.readInt( -maxStep, maxStep );
                if ( reader.hasFailed() )
                    return false;
                outValue = computeValue( step, stepsPerUnit );
                return true;
            }

            /** @brief 이동 칸 둘이 길이 1 안(칸으로 x² + y² ≤ 127²)인가. 축마다 ±127 만 보면 대각선이 √2 까지 나온다. */
            static bool isMoveStepInside( int32 stepX, int32 stepY ) { return stepX * stepX + stepY * stepY <= kAxisMaxStep * kAxisMaxStep; }

            /** @brief 이동 두 축을 칸으로 바꿉니다. 길면 길이 1 로 줄이고, 반올림이 원 밖으로 밀면(0.7071 → 90 칸 둘) 0 쪽으로 버린다. */
            static void computeMoveSteps( const float2& move, int32& outStepX, int32& outStepY )
            {
                float2        clamped = move;
                const float32 length  = MathUtil::sqrt( move._x * move._x + move._y * move._y );
                if ( length > 1.0f )
                    clamped = float2{ move._x / length, move._y / length };
                outStepX = computeStep( clamped._x, ControlIntent::kAxisSteps, kAxisMaxStep );
                outStepY = computeStep( clamped._y, ControlIntent::kAxisSteps, kAxisMaxStep );
                if ( isMoveStepInside( outStepX, outStepY ) )
                    return;
                // 0 쪽으로 버린 칸은 길이가 늘지 않으므로 길이 1 이하 입력이면 늘 원 안이다.
                outStepX = static_cast<int32>( clamped._x * ControlIntent::kAxisSteps );
                outStepY = static_cast<int32>( clamped._y * ControlIntent::kAxisSteps );
            }

            /** @brief 이동 두 칸을 읽습니다. 축마다 범위 밖이거나 길이가 1 을 넘으면 false 이고 @p outMove 는 그대로입니다. */
            [[nodiscard]] static bool readMove( BitReader& reader, float2& outMove )
            {
                int32 stepX{ 0 };
                int32 stepY{ 0 };
                stepX = reader.readInt( -kAxisMaxStep, kAxisMaxStep );
                stepY = reader.readInt( -kAxisMaxStep, kAxisMaxStep );
                if ( reader.hasFailed() )
                    return false;
                if ( isMoveStepInside( stepX, stepY ) == false )
                    return false;
                outMove = float2{ computeValue( stepX, ControlIntent::kAxisSteps ), computeValue( stepY, ControlIntent::kAxisSteps ) };
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ControlViewTick ControlViewTick::makeSeen( float64 serverTick )
    {
        return ControlViewTick{ static_cast<uint64>( MathUtil::max( 0.0, serverTick ) * static_cast<float64>( kUnitsPerTick ) ) };
    }

    void ControlViewTick::write( BitWriter& writer ) const
    {
        writer.writeBool( isPresent() );
        if ( isPresent() == false )
            writer.writeVarUint( _value );
    }

    ControlViewTick ControlViewTick::read( BitReader& reader )
    {
        return reader.readBool() ? makePresent() : ControlViewTick{ reader.readVarUint() };
    }

    ControlTrigger::ControlTrigger( int32 buttonIndex, float32 yaw, float32 pitch, ControlViewTick viewTick )
        : _viewTick{ viewTick }
        , _buttonIndex{ buttonIndex }
        , _yaw{ MathUtil::wrapAngle( yaw ) }
        , _pitch{ pitch }
    {
    }

    void ControlTrigger::clampViewTick( float64 lowestTick, float64 highestTick )
    {
        _viewTick = ControlViewTick::makeSeen( MathUtil::clamp( _viewTick.getServerTick( highestTick ), lowestTick, highestTick ) );
    }
} // namespace sw

namespace sw
{
    void ControlIntent::setButton( optional<int32> buttonIndex, bool bDown )
    {
        if ( isInRange( buttonIndex ) == false )
            return;
        const uint32 bit = 1u << *buttonIndex;
        _buttonDown      = bDown ? ( _buttonDown | bit ) : ( _buttonDown & ~bit );
    }

    bool ControlIntent::wasTriggered( optional<int32> buttonIndex ) const
    {
        if ( isInRange( buttonIndex ) == false )
            return false;
        for ( const ControlTrigger& trigger : _listTrigger )
        {
            if ( trigger.getButton() == *buttonIndex )
                return true;
        }
        return false;
    }

    bool ControlIntent::addTrigger( optional<int32> buttonIndex, float32 yaw, float32 pitch, ControlViewTick viewTick )
    {
        const bool bFull = _listTrigger.size() >= static_cast<size_t>( kMaxTriggers );
        if ( bFull || isInRange( buttonIndex ) == false )
            return false;
        _listTrigger.push_back( ControlTrigger{ *buttonIndex, yaw, pitch, viewTick } );
        return true;
    }

    bool ControlIntent::canAppendTriggers( const ControlIntent& other ) const
    {
        return _listTrigger.size() + other._listTrigger.size() <= static_cast<size_t>( kMaxTriggers );
    }

    void ControlIntent::appendTriggers( const ControlIntent& other )
    {
        for ( const ControlTrigger& trigger : other._listTrigger )
        {
            if ( addTrigger( trigger.getButton(), trigger.getYaw(), trigger.getPitch(), trigger.getViewTick() ) == false )
                return;
        }
    }

    void ControlIntent::setViewTick( ControlViewTick viewTick )
    {
        _viewTick = viewTick;
        for ( ControlTrigger& trigger : _listTrigger )
        {
            trigger.setViewTick( viewTick );
        }
    }

    void ControlIntent::clampViewTicks( float64 lowestTick, float64 presentTick )
    {
        const float64 intentTick = MathUtil::clamp( _viewTick.getServerTick( presentTick ), lowestTick, presentTick );
        _viewTick                = ControlViewTick::makeSeen( intentTick );
        for ( ControlTrigger& trigger : _listTrigger )
        {
            trigger.clampViewTick( lowestTick, intentTick );
        }
    }

    float3 ControlIntent::computeWorldMove() const
    {
        // 요 0 이면 앞 +Z · 오른쪽 +X, 요 90° 면 앞 +X · 오른쪽 −Z(`FirstPersonLook` 과 같다).
        const float32 sinYaw = MathUtil::sin( _controlYaw );
        const float32 cosYaw = MathUtil::cos( _controlYaw );
        return float3{ _move._x * cosYaw + _move._y * sinYaw, _moveUp, -_move._x * sinYaw + _move._y * cosYaw };
    }

    float2 ControlIntent::computeLocalMove( const float3& worldForward ) const
    {
        // 앞(XZ)과 오른쪽(앞을 시계 방향으로 90° 돌린 방향)이다. 요가 0 이면 앞은 +Z 이고 오른쪽은 +X 이다.
        const float32 forwardLength = MathUtil::sqrt( worldForward._x * worldForward._x + worldForward._z * worldForward._z );
        const float32 forwardX      = forwardLength > 0.0f ? worldForward._x / forwardLength : 0.0f;
        const float32 forwardZ      = forwardLength > 0.0f ? worldForward._z / forwardLength : 1.0f;
        const float3  worldMove     = computeWorldMove();
        return float2{ MathUtil::clamp( worldMove._x * forwardZ - worldMove._z * forwardX, -1.0f, 1.0f ),
                       MathUtil::clamp( worldMove._x * forwardX + worldMove._z * forwardZ, -1.0f, 1.0f ) };
    }

    void ControlIntent::setWorldMove( const float3& worldDirection )
    {
        const float32 sinYaw = MathUtil::sin( _controlYaw );
        const float32 cosYaw = MathUtil::cos( _controlYaw );
        float2        move{ worldDirection._x * cosYaw - worldDirection._z * sinYaw, worldDirection._x * sinYaw + worldDirection._z * cosYaw };
        const float32 length = MathUtil::sqrt( move._x * move._x + move._y * move._y );
        if ( length > 1.0f )
            move = float2{ move._x / length, move._y / length };
        _move = move;
    }

    bool ControlIntent::write( BitWriter& writer ) const
    {
        using Internal = ControlIntentInternal;
        // 칸은 `computeStep` 이 ±maxStep 으로 자른 뒤라 범위 밖이 없다. 그래도 실패하면 스트림이 어긋나므로 멈춘다.
        int32 moveStepX{ 0 };
        int32 moveStepY{ 0 };
        Internal::computeMoveSteps( _move, moveStepX, moveStepY );
        bool bWritten = writer.writeInt( moveStepX, -Internal::kAxisMaxStep, Internal::kAxisMaxStep ) &&
                        writer.writeInt( moveStepY, -Internal::kAxisMaxStep, Internal::kAxisMaxStep ) &&
                        Internal::writeValue( writer, _moveUp, kAxisSteps, Internal::kAxisMaxStep ) &&
                        Internal::writeValue( writer, MathUtil::wrapAngle( _controlYaw ), kAngleStepsPerRadian, Internal::kYawMaxStep ) &&
                        Internal::writeValue( writer, _controlPitch, kAngleStepsPerRadian, Internal::kPitchMaxStep );
        for ( const float32 analog : _arrAnalog )
        {
            bWritten = bWritten && Internal::writeValue( writer, analog, kAxisSteps, Internal::kAxisMaxStep );
        }
        if ( bWritten == false || _listTrigger.size() > static_cast<size_t>( kMaxTriggers ) )
            return false;
        writer.writeVarUint( _buttonDown );
        _viewTick.write( writer );
        writer.writeVarUint( _listTrigger.size() );
        for ( const ControlTrigger& trigger : _listTrigger )
        {
            bWritten = bWritten && writer.writeInt( trigger.getButton(), 0, kButtonCount - 1 ) &&
                       Internal::writeValue( writer, trigger.getYaw(), kAngleStepsPerRadian, Internal::kYawMaxStep ) &&
                       Internal::writeValue( writer, trigger.getPitch(), kAngleStepsPerRadian, Internal::kPitchMaxStep );
            trigger.getViewTick().write( writer );
        }
        writer.writeBool( _cursorPoint.has_value() );
        if ( _cursorPoint.has_value() )
        {
            writer.writeFloat( _cursorPoint->_x );
            writer.writeFloat( _cursorPoint->_y );
            writer.writeFloat( _cursorPoint->_z );
        }
        if ( _listCommandByte.size() > static_cast<size_t>( kMaxCommandBytes ) )
            return false;
        writer.writeBool( _listCommandByte.empty() == false );
        if ( _listCommandByte.empty() == false )
            writer.writeBlob( _listCommandByte.data(), static_cast<int32>( _listCommandByte.size() ) );
        return bWritten;
    }

    bool ControlIntent::read( BitReader& reader )
    {
        using Internal = ControlIntentInternal;
        bool bRead     = Internal::readMove( reader, _move ) &&
                     Internal::readValue( reader, kAxisSteps, Internal::kAxisMaxStep, _moveUp ) &&
                     Internal::readValue( reader, kAngleStepsPerRadian, Internal::kYawMaxStep, _controlYaw ) &&
                     Internal::readValue( reader, kAngleStepsPerRadian, Internal::kPitchMaxStep, _controlPitch );
        for ( float32& analog : _arrAnalog )
        {
            bRead = bRead && Internal::readValue( reader, kAxisSteps, Internal::kAxisMaxStep, analog );
        }
        _buttonDown = reader.readVarUint<uint32>();
        _viewTick   = ControlViewTick::read( reader );
        _listTrigger.clear();
        const uint32 triggerCount = reader.readCount( static_cast<uint32>( kMaxTriggers ) ); // 상한을 넘는 수는 깨진 것이다(할당하지 않는다)
        for ( uint32 triggerIndex = 0; bRead && reader.hasFailed() == false && triggerIndex < triggerCount; ++triggerIndex )
        {
            const int32 buttonIndex = reader.readInt( 0, kButtonCount - 1 );
            float32     yaw         = 0.0f;
            float32     pitch       = 0.0f;
            bRead                   = Internal::readValue( reader, kAngleStepsPerRadian, Internal::kYawMaxStep, yaw ) && Internal::readValue( reader, kAngleStepsPerRadian, Internal::kPitchMaxStep, pitch );
            addTrigger( buttonIndex, yaw, pitch, ControlViewTick::read( reader ) );
        }
        _cursorPoint.reset();
        if ( bRead && reader.readBool() )
        {
            const float32 x = reader.readFiniteFloat();
            const float32 y = reader.readFiniteFloat();
            const float32 z = reader.readFiniteFloat();
            _cursorPoint    = float3{ x, y, z };
        }
        _listCommandByte.clear();
        if ( bRead && reader.readBool() )
            bRead = reader.readBlob( _listCommandByte, kMaxCommandBytes );
        if ( bRead == false || reader.hasFailed() )
        {
            *this = ControlIntent{};
            return false;
        }
        return true;
    }

    void ControlIntent::quantize()
    {
        using Internal = ControlIntentInternal;
        int32 moveStepX{ 0 };
        int32 moveStepY{ 0 };
        Internal::computeMoveSteps( _move, moveStepX, moveStepY );
        _move         = float2{ Internal::computeValue( moveStepX, kAxisSteps ), Internal::computeValue( moveStepY, kAxisSteps ) };
        _moveUp       = Internal::quantizeValue( _moveUp, kAxisSteps, Internal::kAxisMaxStep );
        _controlYaw   = Internal::quantizeValue( MathUtil::wrapAngle( _controlYaw ), kAngleStepsPerRadian, Internal::kYawMaxStep );
        _controlPitch = Internal::quantizeValue( _controlPitch, kAngleStepsPerRadian, Internal::kPitchMaxStep );
        for ( float32& analog : _arrAnalog )
        {
            analog = Internal::quantizeValue( analog, kAxisSteps, Internal::kAxisMaxStep );
        }
        for ( ControlTrigger& trigger : _listTrigger )
        {
            trigger = ControlTrigger{ trigger.getButton(), Internal::quantizeValue( trigger.getYaw(), kAngleStepsPerRadian, Internal::kYawMaxStep ),
                                      Internal::quantizeValue( trigger.getPitch(), kAngleStepsPerRadian, Internal::kPitchMaxStep ), trigger.getViewTick() };
        }
        // 커서 점은 비트 그대로 싣는다. 읽기가 거절하는 값(NaN · 무한대)만 여기서 비워 실제 답과 재생 답을 맞춘다.
        const bool bCursorFinite = _cursorPoint.has_value() && MathUtil::isFinite( _cursorPoint->_x ) && MathUtil::isFinite( _cursorPoint->_y ) && MathUtil::isFinite( _cursorPoint->_z );
        if ( bCursorFinite == false )
            _cursorPoint.reset();
    }

    bool ControlIntent::operator==( const ControlIntent& other ) const
    {
        for ( int32 analogIndex = 0; analogIndex < kAnalogCount; ++analogIndex )
        {
            if ( _arrAnalog[analogIndex] != other._arrAnalog[analogIndex] )
                return false;
        }
        return _move._x == other._move._x && _move._y == other._move._y && _moveUp == other._moveUp && _controlYaw == other._controlYaw &&
               _controlPitch == other._controlPitch && _buttonDown == other._buttonDown && _viewTick == other._viewTick && _listTrigger == other._listTrigger &&
               _listCommandByte == other._listCommandByte && _cursorPoint.has_value() == other._cursorPoint.has_value() &&
               ( _cursorPoint.has_value() == false ||
                 ( _cursorPoint->_x == other._cursorPoint->_x && _cursorPoint->_y == other._cursorPoint->_y && _cursorPoint->_z == other._cursorPoint->_z ) );
    }
} // namespace sw
