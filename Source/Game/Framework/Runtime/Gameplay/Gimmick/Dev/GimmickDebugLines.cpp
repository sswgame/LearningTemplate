/**
 * @file GimmickDebugLines.cpp
 * @brief `Gimmick::writeDebugLines`(디버그 HUD `circuit` 섹션의 줄)입니다. 개발 도구 · 테스트만 불러 `Dev/` 에 두고 배포 구성은 짓지 않는다.
 * @details 줄을 받는 글쓴이(`DebugHUDSectionWriter`)가 개발 전용이다. 멤버라 GameFrameworkDev 로 옮기지 못한다(`AIDirectorDebug.cpp` 와 같다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DebugHUDSectionFormat.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include <limits>

namespace sw
{
    void Gimmick::writeDebugLines( DebugHUDSectionWriter& writer, uint32 maxLines ) const
    {
        // 켜진 비트를 포트 이름으로 — 비트 번호는 사람이 읽지 못한다.
        const auto appendPortNames = []( StringBuilder<constant::buffer::kMax256>& outText, const vector<hashed_string>& listPort, uint32 bits )
        {
            const uint32     startSize     = outText.size();
            constexpr size_t kPortBitCount = static_cast<size_t>( std::numeric_limits<uint32>::digits );
            for ( size_t port = 0; port < listPort.size() && port < kPortBitCount; ++port )
            {
                if ( ( bits & ( 1u << static_cast<uint32>( port ) ) ) == 0 )
                    continue;
                if ( outText.size() > startSize )
                    outText.append( ',' );
                outText.append( listPort[port].c_str() );
            }
            if ( outText.size() == startSize )
                outText.append( '-' );
        };
        uint32 lineCount = 0;
        writer.addLineFormat( "step", "%#", _stepIndex );
        for ( int32 node = 0; node < getNodeCount(); ++node )
        {
            if ( ++lineCount > maxLines )
                break;
            const GimmickNodeKind&                   kind = getKind( node );
            StringBuilder<constant::buffer::kMax256> value;
            value.append( "out " );
            appendPortNames( value, kind._listOutput, getOutputBits( node ) );
            value.append( "  in " );
            appendPortNames( value, kind._listInput, getPreviousInputBits( node ) );
            if ( kind._category == GimmickNodeCategory::Trigger )
                value.appendFormat( "  trigger %#", getTriggerValue( node ) );
            if ( kind._floatStateCount > 0 )
                value.appendFormat( "  value %#", getActuatorValue( node ) );
            fixed_string<constant::buffer::kMax128> label;
            label.assignFormatTruncated( "%# (%#)", getNodeID( node ).c_str(), kind._name.c_str() );
            writer.addLine( label.view(), value.view() );
        }
        vector<GimmickOutputTransition> listTransition;
        collectRecentTransitions( listTransition );
        for ( auto it = listTransition.rbegin(); it != listTransition.rend() && ++lineCount <= maxLines; ++it )
        {
            const GimmickNodeKind&                 kind = getKind( it->_node );
            fixed_string<constant::buffer::kMax32> label;
            label.assignFormat( "step %#", it->_stepIndex );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%# ", getNodeID( it->_node ).c_str() );
            appendPortNames( value, kind._listOutput, it->_beforeBits );
            value.append( " -> " );
            appendPortNames( value, kind._listOutput, it->_afterBits );
            writer.addLine( label.view(), value.view() );
        }
    }
} // namespace sw
