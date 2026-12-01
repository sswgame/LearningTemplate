#include "pch.h"

#include "Editor/Panels/Multiplayer/Model/EditorNetEmulationOptions.h"

#include "Core/Math/MathUtil.h"
#include "Core/Network/Transport/NetEmulationTransport.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    namespace
    {
        struct EditorNetEmulationOptionsInternal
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
    EditorNetEmulationOptions EditorNetEmulationOptions::makeLinkOptions( const NetEmulationConditions& conditions )
    {
        using Internal = EditorNetEmulationOptionsInternal;
        EditorNetEmulationOptions emulationOptions;
        emulationOptions._latencyMilliseconds         = static_cast<float32>( conditions._latency.toSeconds() * constant::time::kMillisecondsPerSecond );
        emulationOptions._jitterMilliseconds          = static_cast<float32>( conditions._jitter.toSeconds() * constant::time::kMillisecondsPerSecond );
        emulationOptions._lossPercent                 = conditions._lossRate * Internal::kPercent;
        emulationOptions._bandwidthKilobytesPerSecond = conditions._bandwidthBytesPerSecond / static_cast<int32>( constant::memory::kBytesPerKilobyte );
        return emulationOptions;
    }

    NetEmulationConditions EditorNetEmulationOptions::makeConditions( const EditorNetEmulationOptions& emulationOptions )
    {
        using Internal = EditorNetEmulationOptionsInternal;
        NetEmulationConditions conditions;
        conditions._latency                 = Duration::fromMilliseconds( MathUtil::max( 0.0f, emulationOptions._latencyMilliseconds ) );
        conditions._jitter                  = Duration::fromMilliseconds( MathUtil::max( 0.0f, emulationOptions._jitterMilliseconds ) );
        conditions._lossRate                = MathUtil::clamp( emulationOptions._lossPercent, 0.0f, Internal::kPercent ) / Internal::kPercent;
        conditions._bandwidthBytesPerSecond = MathUtil::max( 0, emulationOptions._bandwidthKilobytesPerSecond ) * static_cast<int32>( constant::memory::kBytesPerKilobyte );
        return conditions;
    }

    const utf8* EditorNetEmulationOptions::toString( NetEmulationDirection direction )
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

    string EditorNetEmulationOptions::makeLinkCommand( NetEmulationDirection direction, const EditorNetEmulationOptions& emulationOptions )
    {
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation %# %#", toString( direction ), makeConditions( emulationOptions ).makeOverrideText() );
        return string( commandBuilder.view() );
    }

    string EditorNetEmulationOptions::makePresetCommand( string_view presetName )
    {
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation both %#", presetName );
        return string( commandBuilder.view() );
    }

    string EditorNetEmulationOptions::makeSpikeCommand( Duration spike )
    {
        utf8 arrBuffer[constant::buffer::kMax32];
        (void)StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, spike > Duration::zero() ? spike.toSecondsFloat32() : 0.0f );
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "net.emulation spike %#", arrBuffer );
        return string( commandBuilder.view() );
    }

    bool EditorNetEmulationOptions::tryParseTarget( string_view text, int32 processCount, int32& outFirstIndex, int32& outLastIndex )
    {
        using Internal         = EditorNetEmulationOptionsInternal;
        int32      firstIndex  = 0;
        int32      lastIndex   = constant::invalid_index::kInt32;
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
