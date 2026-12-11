#include "pch.h"

#include "Dev/Game/Gameplay/Gimmick/GimmickDebugLines.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DebugHUDSectionFormat.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include <limits>

namespace sw
{
    void GimmickDebugLines::write( DebugHUDSectionWriter& writer, const Gimmick& circuit, uint32 maxLines )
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
        writer.addLineFormat( "step", "%#", circuit.getStepIndex() );
        for ( int32 node = 0; node < circuit.getNodeCount(); ++node )
        {
            if ( ++lineCount > maxLines )
                break;
            const GimmickNodeKind&                   kind = circuit.getKind( node );
            StringBuilder<constant::buffer::kMax256> value;
            value.append( "out " );
            appendPortNames( value, kind._listOutput, circuit.getOutputBits( node ) );
            value.append( "  in " );
            appendPortNames( value, kind._listInput, circuit.getPreviousInputBits( node ) );
            if ( kind._category == GimmickNodeCategory::Trigger )
                value.appendFormat( "  trigger %#", circuit.getTriggerValue( node ) );
            if ( kind._floatStateCount > 0 )
                value.appendFormat( "  value %#", circuit.getActuatorValue( node ) );
            fixed_string<constant::buffer::kMax128> label;
            label.assignFormatTruncated( "%# (%#)", circuit.getNodeID( node ).c_str(), kind._name.c_str() );
            writer.addLine( label.view(), value.view() );
        }
        vector<GimmickOutputTransition> listTransition;
        circuit.collectRecentTransitions( listTransition );
        for ( auto it = listTransition.rbegin(); it != listTransition.rend() && ++lineCount <= maxLines; ++it )
        {
            const GimmickNodeKind&                 kind = circuit.getKind( it->_node );
            fixed_string<constant::buffer::kMax32> label;
            label.assignFormat( "step %#", it->_stepIndex );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%# ", circuit.getNodeID( it->_node ).c_str() );
            appendPortNames( value, kind._listOutput, it->_beforeBits );
            value.append( " -> " );
            appendPortNames( value, kind._listOutput, it->_afterBits );
            writer.addLine( label.view(), value.view() );
        }
    }
} // namespace sw
