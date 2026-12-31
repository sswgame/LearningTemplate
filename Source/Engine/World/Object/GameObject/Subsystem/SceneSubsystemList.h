/**
 * @file SceneSubsystemList.h
 * @brief 매니저 하나가 만든 씬 서브시스템의 목록과 범위입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

namespace sw
{
    enum class SceneFrameStep : uint8;

    class GameObjectManager;
    class ISceneSubsystem;
    struct SceneSubsystemRegistration;

    /**
     * @class SceneSubsystemList
     * @brief 이 매니저가 만든 씬 서브시스템과 그 범위입니다 — 만들기 · 의존 순서 · 단계마다의 갱신 · 프레임 일의 대기와 마침을 맡습니다.
     * @details 코어는 서비스 타입을 모르고 등록 줄(`SceneSubsystemRegistration`)만 본다(언리얼 `FSubsystemCollection` 자리).
     */
    class SceneSubsystemList
    {
    public:
        explicit SceneSubsystemList( const ISubsystemLocator* pEngineScope );

        /** @brief 등록된 서비스를 모두 만들어 의존 순서로 세웁니다. 서비스가 생성자에서 매니저를 읽으므로 매니저의 다른 부품이 선 뒤에 부릅니다. */
        void create( GameObjectManager& manager );
        /** @brief 등록 줄의 단계가 @p step 인 서비스를 의존 순서로 갱신합니다. `update` 가 모든 단계 끝에 부른다 — 본문은 부르지 않는다. */
        void update( SceneFrameStep step, GameSeconds deltaTime );
        /** @brief 등록 줄의 마치는 단계가 @p step 인 서비스의 프레임 일을 모두 기다린 뒤 마칩니다(`completeFrameJob`). Low 줄에서 아직 도는 일은 다음 프레임으로 넘긴다. `update` 가 모든 단계 본문 앞에 부른다. */
        void completeJobs( SceneFrameStep step );
        /** @brief 넘긴 프레임 일을 모두 기다립니다(결과는 남긴다). 컴포넌트를 틱 밖에서 지우기 앞(씬 비우기 · 모듈 내림)에 부른다. */
        void waitJobs();

        /** @brief 서비스마다 의존 순서로 @p func( ISceneSubsystem& ) 를 부릅니다. */
        template <typename TFunc>
        void forEach( TFunc&& func ) const
        {
            for ( const Entry& entry : _listEntry )
            {
                func( *entry._pService );
            }
        }
        const SubsystemCollection& getScope() const { return _scope; }

    private:
        struct Entry
        {
            const SceneSubsystemRegistration* _pRegistration{ nullptr };
            ISceneSubsystem*                  _pService{ nullptr };
            ProfileScopeID                    _updateScopeID;   ///< `update` 구간(`GT.Scene.service.<이름>`) — 서비스 이름으로 만들 때 한 번 받는다
            ProfileScopeID                    _completeScopeID; ///< `completeFrameJob` 구간(`GT.Scene.serviceJob.<이름>`)
        };
        /**
         * @brief 프레임 일의 등록 줄이 맞는지 봅니다(만들 때 한 번) — 다음 프레임에 마치는 일(마치는 단계가 넘기는 단계 이하)은 씬 접근 선언이 비었는가, 사이가 겹치는 두 서비스의 일이 겹치는 접근을 선언하지 않았는가.
         * @details 어긋나면 오류로 남긴다. 서비스는 그대로 만든다 — 등록 줄은 정적 데이터라 고칠 곳은 그 줄이고, 이 검사는 그 줄을 쓴 사람이 첫 실행에서 보게 하는 자리다.
         */
        void validateJobs() const;

    private:
        SubsystemCollection _scope;     ///< 기능 서비스(물리 · 오디오 · 내비게이션 …)를 소유한다. 부모는 엔진 범위
        vector<Entry>       _listEntry; ///< 범위의 초기화 순서
    };
} // namespace sw
