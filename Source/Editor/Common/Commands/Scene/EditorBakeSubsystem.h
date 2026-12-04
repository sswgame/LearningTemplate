/**
 * @file EditorBakeSubsystem.h
 * @brief 에디터 프레임에 나눠 도는 오브젝트 단위 베이크(라이트 프로브 · 반사 프로브) 서브시스템의 공통 틀입니다.
 * @details 요청(UI, `requestStart`) → 게임 단계에서 시작(대상 모으기 · 편집 잠금) → 프레임마다 멈출 이유를 묻고 이번 몫을 굽기(`bakeSlice`) → 끝(씬 dirty · 알림).
 *          시작한 프레임에는 굽지 않는다. 상태줄이 "0/N" 과 Cancel 단추를 먼저 그린다.
 *          끝난 횟수 · 도는 중 · 구운 대상 수 감시 값, 게임 단계, 커맨드 함수는 이 형식의 템플릿이라 파생은 등록 줄만 적는다.
 *          언리얼은 정적 조명 · 반사 캡처를 같은 빌드 틀(`FEditorBuildUtils::EditorBuild`)에서 돌리고, 유니티는 `Lightmapping.BakeAsync` 하나가 프로브 · 반사를 함께 굽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Commands/Scene/EditorBakeSession.h"
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw
{
    class GameObjectManager;
    class Scene;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorBakeSubsystem
     * @brief 오브젝트 하나씩 굽는 베이크의 요청 · 시작 · 멈춤 · 끝 알림을 맡습니다. 무엇을 어떻게 굽는가는 파생이 `bakeSlice` 에서 정한다.
     */
    class EditorBakeSubsystem : public EditorSubsystem
    {
    public:
        ~EditorBakeSubsystem() override;

        EditorBakeSubsystem( const EditorBakeSubsystem& )            = delete;
        EditorBakeSubsystem& operator=( const EditorBakeSubsystem& ) = delete;

        void resetToFreshEditor() final;

        /** @brief 활성 씬의 대상(선택한 오브젝트의 대상, 없으면 씬의 모든 대상)을 굽기 시작하라고 요청합니다(UI 쪽 — 다음 게임 단계가 시작한다). 굽는 중이면 아무것도 하지 않습니다. */
        void requestStart() { _startRequested.store( true, std::memory_order_release ); }
        /** @brief 베이크를 멈춥니다. 다 구운 대상은 남고 나머지는 버립니다. 알림에 @p pReason 을 적습니다. */
        void cancel( const utf8* pReason );
        /** @brief 게임 스레드 단계 — 시작 요청이 있으면 시작하고 이번 프레임의 몫을 굽습니다(`SW_EDITOR_GAME_STEP`). */
        void update( const EditorPlaySessionWriteKey& key );

        bool isRunning() const { return _run.isRunning(); }
        /** @brief 이번 베이크의 대상 수입니다. */
        uint32 getTargetCount() const { return static_cast<uint32>( _listObjectID.size() ); }
        /** @brief 지금까지 꺼내 간(굽기 시작했거나 실패한) 대상 수입니다. */
        uint32 getStartedTargetCount() const { return _nextTargetIndex; }
        /** @brief 씬 세대 @p sceneGeneration 에서 끝난(취소 포함) 베이크 횟수입니다. 다른 세대의 베이크는 세지 않는다(`EditorBakeSession`). */
        uint32 getFinishedRunCount( uint64 sceneGeneration ) const { return _run.getFinishedRunCount( sceneGeneration ); }
        /** @brief 활성 씬 세대에서 끝난(취소 포함) 베이크 횟수입니다(`getFinishedRunCount`). */
        uint32 getActiveSceneFinishedRunCount() const;

        /** @brief 게임 단계 함수입니다(`SW_EDITOR_GAME_STEP`). */
        template <class TBake>
        static void runFrame( const EditorPlaySessionWriteKey& key )
        {
            editor::getSubsystem<TBake>().update( key ); // 필수 - 에디터 서브시스템이다
        }
        /** @brief 커맨드 동작입니다(`SW_EDITOR_COMMAND`, `SceneUnrecorded` — 결과는 파생 데이터라 기록하지 않는다). */
        template <class TBake>
        static void requestBake()
        {
            editor::getSubsystem<TBake>().requestStart();
        }
        /** @brief 커맨드 켜짐 조건 — 씬이 있을 때 켠다. 편집 허용 답(플레이 중 · 베이크 중이면 꺼진다)은 레지스트리가 함께 묻는다(`EditorCommandEdit::SceneUnrecorded`). */
        [[nodiscard]] static bool isCommandEnabled();

        /** @brief 감시 값 "활성 씬에서 끝난 베이크 횟수" 입니다. */
        template <class TBake>
        [[nodiscard]] static bool tryGetRunCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( editor::getSubsystem<TBake>().getActiveSceneFinishedRunCount() );
            return true;
        }
        /** @brief 감시 값 "도는 중이면 1" 입니다. */
        template <class TBake>
        [[nodiscard]] static bool tryGetRunning( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = editor::getSubsystem<TBake>().isRunning() ? 1.0 : 0.0;
            return true;
        }
        /** @brief 감시 값 "활성 씬에서 구운 데이터를 가진 TComponent 수" 입니다(정의 · 명시적 인스턴스화는 .cpp — 대상 컴포넌트를 더하면 거기에 한 줄 더한다). */
        template <class TComponent>
        [[nodiscard]] static bool tryGetBakedTargetCount( const GameObjectManager* pManager, float64& outValue );

    protected:
        /** @brief 알림 · 로그에 쓰는 글입니다(정적 문자열). */
        struct BakeText
        {
            const utf8* _pTitle;         ///< "Bake Light Probes"
            const utf8* _pNothingToBake; ///< 대상이 없을 때의 알림
            const utf8* _pTargetLabel;   ///< "volume(s)"
        };

        explicit EditorBakeSubsystem( const BakeText& text );

        /** @brief 굽을 대상의 오브젝트 id 를 모읍니다. 보통 `collectTargetsOf<TComponent>` 한 줄이다. */
        virtual void collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const = 0;
        /** @brief 지금 시작하면 안 되는 이유(정적 문자열)입니다. 시작해도 되면 nullptr 입니다. */
        [[nodiscard]] virtual const utf8* findStartBlocker() const { return nullptr; }
        /** @brief 이번 프레임의 몫을 굽습니다. 남은 대상이 없고 하던 일이 끝났으면 `finish( false )` 를 부른다. */
        virtual void bakeSlice( Scene& scene ) = 0;
        /** @brief 끝날 때(취소 포함) 하던 일을 버립니다. 편집 잠금을 풀기 전에 부른다. */
        virtual void onFinish() {}

        /** @brief 선택한 오브젝트 중 TComponent 가 있는 것, 없으면 씬의 모든 TComponent 의 오브젝트 id 입니다(프레임을 넘어 포인터를 들지 않는다). */
        template <class TComponent>
        static void collectTargetsOf( GameObjectManager& manager, vector<uint64>& outListObjectID );
        /** @brief 활성 씬의 오브젝트 @p objectID 의 TComponent 입니다. 사라졌으면 nullptr 입니다. */
        template <class TComponent>
        [[nodiscard]] static TComponent* findTargetOf( uint64 objectID );

        [[nodiscard]] bool hasNextTarget() const { return _nextTargetIndex < _listObjectID.size(); }
        /** @brief 다음 대상의 오브젝트 id 를 꺼냅니다. `hasNextTarget` 이 true 일 때만 부른다. */
        [[nodiscard]] uint64 takeNextTarget() { return _listObjectID[_nextTargetIndex++]; }
        /** @brief 대상 하나를 구워 넘겼습니다. 씬 dirty 는 잠금을 푼 뒤 `finish` 가 표시한다(잠긴 동안의 표시는 잠금을 지나친 편집으로 센다). */
        void recordBakedTarget() { ++_bakedCount; }
        /** @brief 실패를 오류 로그로 남기고 끝 알림에 싣습니다. */
        void reportFailure( const string& error );
        /** @brief 이미 경고로 알린 실패(쓰기 문의 거절)를 끝 알림에만 싣습니다. */
        void recordReportedFailure( const string& error ) { _lastError = error; }
        /** @brief 편집 잠금을 풀고 결과를 알립니다. */
        void finish( bool bCanceled );

    private:
        /** @brief 활성 씬의 대상을 모아 베이크를 시작합니다(게임 스레드 — 편집 잠금을 건다). 대상이 없으면 바로 끝납니다. 굽는 중이면 아무것도 하지 않습니다. */
        void start( const EditorPlaySessionWriteKey& key );

    private:
        BakeText          _text;
        vector<uint64>    _listObjectID; ///< 굽을 대상의 오브젝트
        string            _lastError;
        EditorBakeSession _run; ///< 돌고 있는가 · 편집 잠금 · 멈출 이유 · 끝난 횟수
        uint32            _nextTargetIndex;
        uint32            _bakedCount;
        atomic<bool>      _startRequested;       ///< UI 가 남긴 시작 요청(`requestStart`) — 게임 단계가 받는다
        uint8             _bDeferFirstSlice : 1; ///< 시작한 프레임의 `update` 는 굽지 않고 넘긴다(상태줄이 먼저 그려지게)
    };
} // namespace sw::editor
