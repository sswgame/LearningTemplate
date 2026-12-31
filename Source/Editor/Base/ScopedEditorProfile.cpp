#include "pch.h"

#include "Editor/Base/ScopedEditorProfile.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 프로파일러는 호스트 서비스라 호스트 범위만 봅니다 — 렌더 스레드의 구간도 등록한다(`findSubsystem` 은 에디터 스레드 전용이다). */
        FrameProfilerSubsystem* findFrameProfiler()
        {
            return ISubsystemLocator::findSubsystemFrom<FrameProfilerSubsystem>( EditorSubsystem::findHostSubsystems() );
        }
    } // namespace

    ProfileScopeID ScopedEditorProfile::registerScope( const utf8* pName, source_location location )
    {
        FrameProfilerSubsystem* pProfiler = findFrameProfiler(); // 선택: 정적 초기화 중에는 서비스가 아직 없다 — 빈 슬롯을 돌려주는 것이 계약이다
        return pProfiler != nullptr ? pProfiler->registerScopeSite( pName, location ) : ProfileScopeID{};
    }

    ProfileScopeID ScopedEditorProfile::registerNamedScope( const utf8* pPrefix, const utf8* pName, source_location location )
    {
        FrameProfilerSubsystem* pProfiler = findFrameProfiler(); // 선택: registerScope 와 같다
        return pProfiler != nullptr ? pProfiler->registerNamedScopeSite( pPrefix, pName, location ) : ProfileScopeID{};
    }
} // namespace sw::editor
