#include "pch.h"

#include "Dev/Game/Gameplay/Gimmick/GimmickDebugLines.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include <limits>

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGimmickDebugLinesField{};
        template <>
        constexpr PrivateField<&Gimmick::_listNode> kGimmickDebugLinesField<struct ListNode>{};
    } // namespace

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
        writer.addLineFormat( "step", "%#", circuit.getStepIndex() );
        writer.setRemainingLineLimit( maxLines ); // 머리 줄(step)은 상한에 들지 않는다
        for ( int32 node = 0; node < circuit.getNodeCount(); ++node )
        {
            const GimmickNodeType&                   type = circuit.getType( node );
            StringBuilder<constant::buffer::kMax256> value;
            value.append( "out " );
            appendPortNames( value, type._listOutput, circuit.getOutputBits( node ) );
            value.append( "  in " );
            appendPortNames( value, type._listInput, kGimmickDebugLinesField<ListNode>.read( circuit )[static_cast<size_t>( node )]._previousInputBits );
            if ( type._category == GimmickNodeCategory::Trigger )
                value.appendFormat( "  trigger %#", kGimmickDebugLinesField<ListNode>.read( circuit )[static_cast<size_t>( node )]._triggerValue );
            if ( type._floatStateCount > 0 )
                value.appendFormat( "  value %#", circuit.getActuatorValue( node ) );
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "%# (%#)", circuit.getNodeID( node ).c_str(), type._name.c_str() );
            writer.addLine( label.view(), value.view() );
        }
        vector<Gimmick::OutputTransition> listTransition;
        circuit.collectRecentTransitions( listTransition );
        for ( auto it = listTransition.rbegin(); it != listTransition.rend(); ++it )
        {
            const GimmickNodeType&                 type = circuit.getType( it->_node );
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "step %#", it->_stepIndex );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%# ", circuit.getNodeID( it->_node ).c_str() );
            appendPortNames( value, type._listOutput, it->_beforeBits );
            value.append( " -> " );
            appendPortNames( value, type._listOutput, it->_afterBits );
            writer.addLine( label.view(), value.view() );
        }
    }
} // namespace sw
