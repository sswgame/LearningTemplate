#include "pch.h"

#include "Engine/Renderer/Capture/ScreenshotLocalTime.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

namespace sw
{
    AbsolutePath ScreenshotLocalTime::makeDefaultPath( const LocalCalendarTime& localTime )
    {
        utf8 arrFileName[LocalCalendarTime::kFileNameTextLength + 1];
        localTime.writeFileNameText( arrFileName );
        StringBuilder<constant::buffer::kMax32> fileName;
        fileName.appendFormat( "%#.png", arrFileName );
        return ProcessRoots::get()._saved.join( kScreenshotFolderName ).join( fileName.view() );
    }

    AbsolutePath ScreenshotLocalTime::makeDefaultPathNow()
    {
        // 같은 초의 두 번째 사진(같은 프로세스든 다른 프로세스든)이 앞 사진을 덮지 않게 이름을 먼저 잡는다(`-2` …).
        const AbsolutePath path = makeDefaultPath( WallClock::getLocalCalendarNow() );
        return FileUtil::reserveUniquePath( path.removeExtension(), PathText::getExtension( path.str() ), FileEntryKind::File );
    }
} // namespace sw
