#include "pch.h"

#include "Game/Framework/Client/Flow/LoadingScreenViewModel.h"

namespace sw
{
    void LoadingScreenViewModel::setProgress( optional<float32> progress )
    {
        if ( progress.has_value() )
            (void)setRatio( _progress, *progress );
        // 진행 막대 · 팁은 입력을 받지 않는다.
        (void)setShown( _progressVisibility, progress.has_value() );
    }

    void LoadingScreenViewModel::setTip( const string& tip )
    {
        (void)set( _tip, tip ); // 팁은 현지화 키(원문)다 — 글 위젯이 그릴 때 푼다(표에 없으면 원문 그대로)
        (void)setShown( _tipVisibility, tip.empty() == false );
    }
} // namespace sw
