#include "pch.h"

#include "Dev/Tools/Client/Capture/OverdrawMeasureSubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"

namespace sw
{
    namespace
    {
        struct OverdrawMeasureSubsystemInternal
        {
            static constexpr int32  kSectionOrder     = 49;
            static constexpr uint32 kDefaultThreshold = 4;

            /** @brief 읽고 나면 버리는 화면이라 한 이름을 덮어씁니다. */
            static AbsolutePath makeShotPath() { return ProcessRoots::get()._output.join( constant::path::kScreenshotsFolder ).join( "overdraw_measure.ppm" ); }

            /** @brief `overdraw.measure [layers]`: 다음 프레임의 화면에서 겹침을 잽니다. 보기 모드는 `gv_viewMode Overdraw` 로 먼저 바꿉니다. */
            static DevCommandResult runMeasure( const vector<string>& listArgument )
            {
                uint64 threshold = kDefaultThreshold;
                if ( listArgument.empty() == false && StringUtil::parseUint64( listArgument[0], threshold ) == false )
                    return DevCommandFailure::make( "overdraw.measure: the layer count must be a number" );
                OverdrawMeasureSubsystem* const pMeasure = engine::EngineScopeUtil::findSubsystem<OverdrawMeasureSubsystem>();
                if ( pMeasure == nullptr || pMeasure->request( static_cast<uint32>( threshold ) ) == false )
                    return DevCommandFailure::make( "overdraw.measure: this host cannot capture the screen (see the log)" );
                return DevCommandReply::okFormat( "overdraw measurement requested (threshold %# layers)", threshold );
            }

            static void writeOverdraw( DebugHUDSectionWriter& writer )
            {
                OverdrawMeasureSubsystem* const pMeasure = engine::EngineScopeUtil::findSubsystem<OverdrawMeasureSubsystem>();
                if ( pMeasure == nullptr )
                    return;
                pMeasure->poll();
                if ( pMeasure->isPending() )
                    writer.addLine( "state", "measuring" );
                if ( pMeasure->hasResult() == false )
                {
                    writer.addLine( "result", "none (gv_viewMode Overdraw, overdraw.measure)" );
                    return;
                }
                const OverdrawStats& result = pMeasure->getResult();
                writer.addLineFormat( "average layers", "%.2f", result._averageLayers );
                writer.addLineFormat( "max layers", "%#%#", result._maxLayers, result._bSaturated ? "+" : "" );
                writer.addLineFormat( "over threshold", "%.1f %% (> %# layers)", result._overThresholdFraction * constant::ratio::kPercent<float64>, result._threshold );
            }

            /** @brief 감시 값 `Overdraw.MaxLayers` 입니다. 잰 결과가 없으면 0 이라 시나리오가 `atLeast="1"` 로 기다립니다. */
            [[nodiscard]] static bool tryGetMaxLayers( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                OverdrawMeasureSubsystem* const pMeasure = engine::EngineScopeUtil::findSubsystem<OverdrawMeasureSubsystem>();
                if ( pMeasure == nullptr )
                    return false;
                pMeasure->poll();
                outValue = pMeasure->hasResult() ? static_cast<float64>( pMeasure->getResult()._maxLayers ) : 0.0;
                return true;
            }
        };
    } // namespace

    OverdrawStats OverdrawStats::compute( const AutomationImage& image, uint32 threshold )
    {
        OverdrawStats statistics;
        statistics._threshold   = threshold;
        const size_t pixelCount = static_cast<size_t>( image._width ) * image._height;
        if ( pixelCount == 0 || image._listRGB.size() < pixelCount * 3u )
            return statistics;
        uint64 layerSum  = 0;
        size_t overCount = 0;
        for ( size_t pixel = 0; pixel < pixelCount; ++pixel )
        {
            const uint8  red    = image._listRGB[pixel * 3u];
            const uint32 layers = MathUtil::roundToInt<uint32>( static_cast<float32>( red ) / kRedPerLayer );
            layerSum += layers;
            overCount += layers > threshold ? 1u : 0u;
            statistics._maxLayers = MathUtil::max( statistics._maxLayers, layers );
            statistics._bSaturated |= red == kSaturatedRed;
        }
        statistics._averageLayers         = static_cast<float64>( layerSum ) / static_cast<float64>( pixelCount );
        statistics._overThresholdFraction = static_cast<float64>( overCount ) / static_cast<float64>( pixelCount );
        return statistics;
    }

    OverdrawMeasureSubsystem::OverdrawMeasureSubsystem()
        : _result{}
        , _pendingTicket{ 0 }
        , _pendingThreshold{ 0 }
        , _bHasResult{ SW_FALSE }
    {
    }

    SubsystemHostMask OverdrawMeasureSubsystem::getSubsystemHost() const
    {
        return EngineSubsystemHost::kClient;
    }

    bool OverdrawMeasureSubsystem::request( uint32 threshold )
    {
        _pendingThreshold = threshold;
        _pendingTicket    = ScreenshotRequestQueueSubsystem::requestScreenshot( OverdrawMeasureSubsystemInternal::makeShotPath() );
        _bHasResult       = SW_FALSE;
        return _pendingTicket != 0;
    }

    void OverdrawMeasureSubsystem::poll()
    {
        if ( _pendingTicket == 0 )
            return;
        const ScreenshotTicketState state = ScreenshotRequestQueueSubsystem::findScreenshotResult( _pendingTicket );
        if ( state == ScreenshotTicketState::Pending )
            return;
        _pendingTicket = 0;
        if ( state != ScreenshotTicketState::Written )
        {
            SW_LOG_ERROR_ID( "OverdrawMeasure.ShotNotWritten", "겹침 측정용 화면을 쓰지 못했다" );
            return;
        }
        const expected<AutomationImage> image = AutomationImage::loadPpm( OverdrawMeasureSubsystemInternal::makeShotPath() );
        if ( image.has_value() == false )
        {
            SW_LOG_ERROR_ID( "OverdrawMeasure.ImageNotRead", "겹침 측정용 화면을 읽지 못했다" );
            return;
        }
        _result     = OverdrawStats::compute( *image, _pendingThreshold );
        _bHasResult = SW_TRUE;
    }

    SW_DEV_COMMAND( OverdrawMeasure, "overdraw.measure", "overdraw.measure [layers]", "Count overdraw layers of the next frame (view mode Overdraw)", &OverdrawMeasureSubsystemInternal::runMeasure );
    SW_DEBUG_HUD_SECTION( overdraw, "overdraw", "Overdraw numbers", OverdrawMeasureSubsystemInternal::kSectionOrder, DebugHUDSectionFlag::None, &OverdrawMeasureSubsystemInternal::writeOverdraw );
    SW_AUTOMATION_WATCH( overdrawMaxLayers, "Overdraw.MaxLayers", "Most layers any pixel of the last overdraw.measure shot was drawn (0 before a result)", &OverdrawMeasureSubsystemInternal::tryGetMaxLayers, Render );
} // namespace sw
