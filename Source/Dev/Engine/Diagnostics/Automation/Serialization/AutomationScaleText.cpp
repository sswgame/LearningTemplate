#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/Serialization/AutomationScaleText.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct AutomationScaleTextInternal
        {
            /**
             * @brief @p text 안의 `{scale}` · `{scale*K}`(K 는 양의 정수)를 규모 @p scale 로 바꾼 글입니다.
             * @details @p scale 이 0(부하 시나리오가 아니다)인데 자리 표시가 있거나, 모양이 틀리거나(`{scale*0}` · `{scale+1}` · 닫히지 않음), 곱이 int32 를 넘으면 오류입니다 —
             *          안 바뀐 글이 단계에 남으면 규모와 상관없는 부하를 재고도 통과한다.
             */
            [[nodiscard]] static expected<string> expandScale( string_view text, uint32 scale )
            {
                const string_view                        tokenHead{ kAutomationScaleTokenHead };
                StringBuilder<constant::buffer::kMax256> expanded;
                string_view                              rest     = text;
                size_t                                   position = rest.find( tokenHead );
                while ( position != string_view::npos )
                {
                    if ( scale == 0 )
                        return unexpected( Error{ Error::Type::InvalidArgument, "{scale} needs <Load scales=\"...\"/>", text } );
                    const size_t end = rest.find( '}', position );
                    if ( end == string_view::npos )
                        return unexpected( Error{ Error::Type::InvalidArgument, "{scale has no closing brace", text } );
                    const string_view factorText  = rest.substr( position + tokenHead.size(), end - position - tokenHead.size() );
                    uint64            factor      = 1;
                    const bool        bFactorFits = factorText.empty() || ( factorText.front() == '*' && StringUtil::parseDecimalDigits( factorText.substr( 1 ), factor, MathUtil::kMaxInt32 ) && factor > 0 );
                    if ( bFactorFits == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "write the scale as {scale} or {scale*K} with a positive whole number K", text } );
                    const uint64 value = static_cast<uint64>( scale ) * factor;
                    if ( value > static_cast<uint64>( MathUtil::kMaxInt32 ) )
                        return unexpected( Error{ Error::Type::InvalidArgument, "the scaled value does not fit in int32", text } );
                    expanded.append( rest.substr( 0, position ) );
                    expanded.append( value );
                    rest     = rest.substr( end + 1 );
                    position = rest.find( tokenHead );
                }
                expanded.append( rest );
                return expanded.toString();
            }
        };
    } // namespace

    expected<void> AutomationScaleText::expandAttributes( const XMLNode& node, uint32 scale )
    {
        for ( XMLNode::Attribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const string_view value{ attribute.getValue() };
            if ( StringUtil::contains( value, kAutomationScaleTokenHead ) == false )
                continue;
            expected<string> expanded = AutomationScaleTextInternal::expandScale( value, scale );
            if ( expanded.has_value() == false )
                return unexpected( std::move( expanded ).error() );
            node.setAttribute( attribute.getName(), string_view{ *expanded } );
        }
        return {};
    }
} // namespace sw
