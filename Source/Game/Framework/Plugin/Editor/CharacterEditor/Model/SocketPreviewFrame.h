/**
 * @file SocketPreviewFrame.h
 * @brief 캐릭터 편집 창 미리보기의 소켓 자리 계산 재료입니다 — 몸의 지금 포즈(뼈 배열 하나)와, 편집 중 소켓 정의를 푼 표(`ResolvedSocketTable`).
 * @details 소켓 축(`gatherSocketAxes`)과 기즈모 자리(`findSocketGizmoFrame`)가 같은 포즈를 쓴다 — 프레임마다 뼈 수만큼 행렬을 한 번만 옮긴다.
 *          표는 소켓 표 세대(`SocketEditModel::getRevision`)와 뼈 이름 · 부모가 같으면 다시 풀지 않는다(프레임마다 소켓 표 사본 · 검증 · 이름 표 재구성을 하지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Socket/ResolvedSocketTable.h"

namespace sw
{
    class SkeletalMeshComponent;
    class Skeleton;
    class SocketSet;
} // namespace sw

namespace sw::editor
{
    /** @class SocketPreviewFrame @brief 미리보기 몸의 포즈 뼈 배열과 풀어 둔 소켓 표를 쥡니다. 패널 하나가 하나 쥐고 프레임마다 쓴다. */
    class SocketPreviewFrame
    {
    public:
        SocketPreviewFrame();

        /**
         * @brief 몸의 지금 포즈를 뼈 배열에 옮깁니다. 스켈레톤의 뼈 이름 · 부모가 지난번과 다르면 바인드 뼈를 다시 만들고 풀어 둔 표를 버립니다.
         * @details 포즈가 아직 없으면 바인드 포즈 그대로 둔다(정상).
         */
        void refreshPose( const SkeletalMeshComponent& unit );
        /**
         * @brief 소켓 표 @p sockets(세대 @p revision)를 푼 표를 준비합니다. 세대 · 뼈가 지난번과 같으면 다시 풀지 않습니다.
         * @return 풀렸으면 true 입니다. 모르는 부모 본 같은 편집 오류면 false 이고 이유는 `getResolveError` 입니다(같은 입력의 오류도 다시 풀지 않고 그대로 낸다).
         */
        [[nodiscard]] bool resolve( const SocketSet& sockets, uint32 revision );

        /** @brief 몸의 지금 포즈(`refreshPose` 가 옮긴 것)입니다. */
        const CharacterBoneArray& getPoseBones() const { return _poseBones; }
        /** @brief `resolve` 가 푼 표입니다(`resolve` 가 true 일 때만 뜻이 있다). */
        const ResolvedSocketTable& getTable() const { return _table; }
        /** @brief `resolve` 가 false 였을 때의 이유입니다. */
        const string& getResolveError() const { return _resolveError; }

    private:
        /** @brief 뼈 배열 @p bones 의 뼈 이름 · 부모가 @p skeleton 과 같으면 true 입니다(행렬은 보지 않는다 — 표는 이름 · 부모만 쓴다). */
        static bool isSameBones( const CharacterBoneArray& bones, const Skeleton& skeleton );

    private:
        CharacterBoneArray  _bindBones;
        CharacterBoneArray  _poseBones;
        ResolvedSocketTable _table;
        string              _resolveError;
        uint32              _resolvedRevision;
        uint8               _bTableValid : 1; ///< `_table` · `_resolveError` 가 `_resolvedRevision` 와 지금 뼈로 푼 결과다
        uint8               _bResolved   : 1; ///< 그 풀이가 성공했다
    };
} // namespace sw::editor
