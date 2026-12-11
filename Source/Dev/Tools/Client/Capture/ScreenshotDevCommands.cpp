#include "pch.h"

#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Renderer/Capture/ScreenshotLocalTime.h"
#include "Engine/Renderer/RenderThread.h"

namespace sw
{
    namespace
    {
        /** @brief 개발 명령 `screenshot` 입니다. */
        struct ScreenshotCommandInternal
        {
            /** @brief `screenshot [file]`: 다음 프레임의 화면을 PNG 로 저장합니다(파일을 주지 않으면 `Saved/Screenshots/<시각>.png`). */
            static DevCommandResult runScreenshot( const vector<string>& listArgument )
            {
                if ( listArgument.size() > 1 )
                    return DevCommandFailure::invalidArguments();
                AbsolutePath path;
                if ( listArgument.empty() )
                {
                    path = ScreenshotLocalTime::makeDefaultPathNow();
                }
                else
                {
                    const expected<AbsolutePath, DevCommandFailure> read = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                    if ( read.has_value() == false )
                        return DevCommandFailure::make( read.error()._reason );
                    path = *read;
                }
                if ( path.empty() )
                    return DevCommandFailure::make( "screenshot: could not reserve a file name (see the log)" );
                RenderThread::requestScreenshot( path );
                StringBuilder<constant::buffer::kMax512> reply;
                reply.appendFormat( "screenshot requested: %#", path.str() );
                return DevCommandReply::ok( string( reply.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( Screenshot, "screenshot", "screenshot [file]", "Save the next frame as PNG (default Saved/Screenshots/<time>.png)",
                    &ScreenshotCommandInternal::runScreenshot );
} // namespace sw
