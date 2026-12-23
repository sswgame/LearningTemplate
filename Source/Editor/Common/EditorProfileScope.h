/**
 * @file EditorProfileScope.h
 * @brief 에디터 모듈의 프레임 계측 구간(`SW_EDITOR_PROFILE_SCOPE`)입니다 — 엔진의 `SW_PROFILE_SCOPE` 와 같은 테이블에 쌓입니다.
 * @details 엔진 매크로는 `engine::getSubsystem<FrameProfilerSubsystem>()`(엔진 내부 서비스 테이블)를 부르므로 에디터 모듈은 쓸 수 없다. 여기서는 호스트 서비스 범위에서
 *          프로파일러를 받아 같은 테이블에 등록한다. 구간 이름은 엔진이 복사해 보관한다(`FrameProfilerSubsystem::registerScope`) — 모듈을 다시 로드해도 테이블이 매달린
 *          포인터를 들지 않는다. 지점은 함수 지역 static 이라 모듈을 다시 올리면 다시 등록되고, 같은 이름은 같은 슬롯이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    /**
     * @struct EditorProfileScope
     * @brief `SW_EDITOR_PROFILE_SCOPE` 의 등록 진입점입니다.
     */
    struct EditorProfileScope
    {
        /** @brief 구간 지점을 등록합니다. 프로파일러 서비스가 없으면 아무 데도 쌓이지 않는 지점(빈 슬롯)입니다. */
        static ProfileScopeID registerScope( const utf8* pName, const utf8* pFunction, SourceLocation location = SourceLocation::current() )
        {
            FrameProfilerSubsystem* pProfiler = findProfiler(); // 선택: 정적 초기화 중에는 서비스가 아직 없다 — 빈 슬롯을 돌려주는 것이 계약이다
            return pProfiler != nullptr ? pProfiler->registerScopeSite( pName, pFunction, location ) : makeEmptyScope();
        }
        /**
         * @brief 실행 중에 정해지는 이름(@p pPrefix 뒤에 @p pName)의 구간을 등록합니다 — 등록 줄을 도는 쪽(프레임 단계)이 줄마다 한 번 받아 든다(`FrameProfilerSubsystem::registerEngineNamedScope` 의 에디터 짝).
         * @details 디스패치하는 쪽이 구간을 열어 새 단계도 계측에서 빠지지 않는다. 프로파일러 서비스가 없으면 빈 슬롯입니다.
         */
        static ProfileScopeID registerNamedScope( const utf8* pPrefix, const utf8* pName, const utf8* pFunction, SourceLocation location = SourceLocation::current() )
        {
            FrameProfilerSubsystem* pProfiler = findProfiler(); // 선택: registerScope 와 같다
            return pProfiler != nullptr ? pProfiler->registerNamedScopeSite( pPrefix, pName, pFunction, location ) : makeEmptyScope();
        }

    private:
        /** @brief 프로파일러는 호스트 서비스라 호스트 범위만 봅니다 — 렌더 스레드의 구간도 등록한다(`findSubsystem` 은 에디터 스레드 전용이다). */
        static FrameProfilerSubsystem* findProfiler() { return findSubsystemFrom<FrameProfilerSubsystem>( internal::findHostSubsystems() ); }

        static ProfileScopeID makeEmptyScope()
        {
            ProfileScopeID emptyID{};
            emptyID._slot = FrameProfilerSubsystem::kInvalidSlot;
            return emptyID;
        }
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorRegistrationScopes
     * @brief 등록 목록 하나의 줄별 계측 구간(`<머리><id>`)입니다. 목록 세대가 바뀔 때만 다시 받는다(`getEditorState` 에 두면 모듈을 다시 올릴 때 새로 받는다).
     * @details 구간을 줄의 몸통이 아니라 도는 쪽이 열어, 새 등록이 구간 없이 들어오지 못한다(`SceneFrameSystemList` 가 시스템 이름으로 구간을 여는 것과 같은 자리).
     *          목록마다 한 스레드가 돈다.
     */
    template <typename TRegistration>
    struct EditorRegistrationScopes
    {
        uint32                 _generation{ constant::invalid_index::kUint32 };
        vector<ProfileScopeID> _listScopeID;

        /** @brief 순서대로 @p index 번째 줄의 구간입니다. 목록이 바뀌었으면 그 자리에서 다시 받는다. */
        const ProfileScopeID& getOrCreate( const utf8* pPrefix, uint32 index )
        {
            using Registry          = NamedEntryRegistry<TRegistration>;
            const uint32 generation = Registry::getList().getGeneration();
            if ( generation != _generation )
            {
                _generation = generation;
                _listScopeID.clear();
                for ( uint32 scopeIndex = 0; scopeIndex < Registry::getCount(); ++scopeIndex )
                {
                    _listScopeID.push_back( EditorProfileScope::registerNamedScope( pPrefix, Registry::getAt( scopeIndex )._pID, __func__ ) );
                }
            }
            return _listScopeID[index];
        }
    };
} // namespace sw::editor

/** @brief 이 스코프의 CPU 시간을 name 구간에 쌓습니다(에디터 모듈용 `SW_PROFILE_SCOPE`). */
#define SW_EDITOR_PROFILE_SCOPE( name ) SW_PROFILE_SCOPE_INTERNAL( ::sw::editor::EditorProfileScope::registerScope, name )
