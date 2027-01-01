#include "pch.h"

#include "Dev/Tools/Client/Capture/ScreenshotPath.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/DateTime.h"
#include "Core/Time/WallClock.h"

namespace sw
{
    AbsolutePath ScreenshotPath::make( const DateTime& localTime )
    {
        utf8 arrFileName[DateTime::kFileNameTextLength + 1];
        localTime.writeFileNameText( arrFileName );
        StringBuilder<constant::buffer::kMax32> fileName;
        fileName.appendFormat( "%#.png", arrFileName );
        return ProcessRoots::get()._output.join( constant::path::kOutputFolders._pScreenshots ).join( fileName.view() );
    }

    AbsolutePath ScreenshotPath::reserve()
    {
        // 같은 초의 두 번째 사진(같은 프로세스든 다른 프로세스든)이 앞 사진을 덮지 않게 이름을 먼저 잡는다(`-2` …).
        const AbsolutePath path = make( WallClock::getLocalCalendarNow() );
        return FileUtil::reserveUniquePath( path.removeExtension(), PathUtil::getExtension( path.str() ), FileEntryType::File );
    }
} // namespace sw
