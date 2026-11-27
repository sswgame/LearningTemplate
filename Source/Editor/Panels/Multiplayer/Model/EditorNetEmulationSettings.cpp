#include "pch.h"

#include "Editor/Panels/Multiplayer/Model/EditorNetEmulationSettings.h"

#include "Core/Math/MathUtil.h"
#include "Core/Network/Transport/NetEmulationTransport.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    namespace
    {
        struct EditorNetEmulationSettingsInternal
        {
            /** @brief 비율(0~1) ↔ 백분율입니다. */
            static constexpr float32 kPercent = 100.0f;
            /** @brief 클라이언트 대상 글의 머리입니다(`client2`). */
            static constexpr string_view kClientPrefix = "client";
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    EditorNetEmulationSettings EditorNetEmulationSettings::makeLinkSettings( const NetEmulationConditions& conditions )
    {
        using Internal = EditorNetEmulationSettingsInternal;
        EditorNetEmulationSettings settings;
        settings._latencyMilliseconds         = static_cast<float32>( conditions._latency * constant::time::kMillisecondsPerSecond );
        settings._jitterMilliseconds          = static_cast<float32>( conditions._jitter * constant::time::kMillisecondsPerSecond );
        settings._lossPercent                 = conditions._lossRate * Internal::kPercent;
        settings._bandwidthKilobytesPerSecond = conditions._bandwidthBytesPerSecond / static_cast<int32>( constant::memory::kBytesPerKilobyte );
        return settings;
    }

    NetEmulationConditions EditorNetEmulationSettings::makeConditions( const EditorNetEmulationSettings& settings )
    {
        using Internal = EditorNetEmulationSettingsInternal;
        NetEmulationConditions conditions;
        conditions._latency                 = static_cast<float64>( MathUtil::max( 0.0f, settings._latencyMilliseconds ) ) / constant::time::kMillisecondsPerSecond;
        conditions._jitter                  = static_cast<float64>( MathUtil::max( 0.0f, settings._jitterMilliseconds ) ) / constant::time::kMillisecondsPerSecond;
        conditions._lossRate                = MathUtil::clamp( settings._lossPercent, 0.0f, Internal::kPercent ) / Internal::kPercent;
        conditions._bandwidthBytesPerSecond = MathUtil::max( 0, settings._bandwidthKilobytesPerSecond ) * static_cast<int32>( constant::memory::kBytesPerKilobyte );
        return conditions;
    }

    const utf8* EditorNetEmulationSettings::toString( NetEmulationDirection direction )
    {
        switch ( direction )
        {
            case NetEmulationDirection::Up:
                return "up";
            case NetEmulationDirection::Down:
                return "down";
            case NetEmulationDirection::Both:
                return "both";
        }
        return "both";
    }

    string EditorNetEmulationSettings::makeLinkCommand( NetEmulationDirection direction, const EditorNetEmulationSettings& settings )
    {
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation %# %#", toString( direction ), makeConditions( settings ).makeOverrideText() );
        return string( commandBuilder.view() );
    }

    string EditorNetEmulationSettings::makePresetCommand( string_view presetName )
    {
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation both %#", presetName );
        return string( commandBuilder.view() );
    }

    string EditorNetEmulationSettings::makeSpikeCommand( float32 seconds )
    {
        utf8 arrBuffer[constant::buffer::kMax32];
        (void)StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, MathUtil::max( 0.0f, seconds ) );
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation spike %#", arrBuffer );
        return string( commandBuilder.view() );
    }

    bool EditorNetEmulationSettings::tryParseTarget( string_view text, int32 processCount, int32& outFirstIndex, int32& outLastIndex )
    {
        using Internal         = EditorNetEmulationSettingsInternal;
        int32      firstIndex  = 0;
        int32      lastIndex   = -1;
        int32      number      = 0;
        const bool bClientName = text.size() > Internal::kClientPrefix.size() && text.substr( 0, Internal::kClientPrefix.size() ) == Internal::kClientPrefix &&
                                 StringUtil::parseInt( text.substr( Internal::kClientPrefix.size() ), number ) && number >= 1;
        const bool bProcessNumber = bClientName == false && StringUtil::parseInt( text, number ) && number >= 0;
        if ( text == "all" )
        {
            lastIndex = processCount - 1;
        }
        else if ( text == "server" )
        {
            lastIndex = 0;
        }
        else if ( text == "clients" )
        {
            firstIndex = 1;
            lastIndex  = processCount - 1;
        }
        else if ( bClientName || bProcessNumber )
        {
            firstIndex = number;
            lastIndex  = number;
        }
        else
        {
            return false;
        }
        if ( firstIndex > lastIndex || lastIndex >= processCount )
            return false;
        outFirstIndex = firstIndex;
        outLastIndex  = lastIndex;
        return true;
    }
} // namespace sw::editor
