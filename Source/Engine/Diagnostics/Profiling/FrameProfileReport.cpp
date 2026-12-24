#include "pch.h"

#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "sw/config/ScriptReadMembers/FrameProfileReport.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

namespace sw
{
    bool FrameProfileReport::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( JSONSerializer::saveToFile( absPath, this, *StaticType() ) == false )
        {
            SW_LOG_ERROR_ID( "FrameProfileReport.SaveFailed", "[Profile] could not write the profile report %#", absPath.str() );
            return false;
        }
        SW_LOG_INFO_ID( "FrameProfileReport.Saved", "[Profile] report saved to %# (%# frames, %# us/frame)", absPath.str(), _frames, _microPerFrame );
        return true;
    }
} // namespace sw
