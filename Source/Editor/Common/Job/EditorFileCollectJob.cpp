#include "pch.h"

#include "Editor/Common/Job/EditorFileCollectJob.h"

#include "Core/File/FileUtil.h"

namespace sw::editor
{
    optional<vector<DiskPath>> EditorFileCollectInput::collect( const EditorFileCollectInput& input, const StopToken& stopToken )
    {
        vector<DiskPath> listFile;
        // 표시용 목록이다 — 폴더가 없으면 빈 목록이 맞고, 도중에 멈춘 목록은 collectFiles 가 경로와 함께 알린 뒤 모은 데까지 보인다.
        for ( const DiskPath& folder : input._listFolder )
        {
            (void)FileUtil::collectFiles( folder, input._extension, listFile, input._depth, stopToken ); // 목록 뒤에 덧붙인다
            if ( stopToken.isStopRequested() )
                return nullopt; // 종료가 시작돼 훑기가 멈췄다 — 짧은 목록을 싣지 않는다
        }
        return listFile;
    }
} // namespace sw::editor
