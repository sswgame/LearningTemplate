/**
 * @file SocketEditModel.h
 * @brief 소켓 에셋(`*.sockets.xml`) 편집 모델입니다 — 소켓 추가 · 삭제 · 이름 바꾸기 · 부모 · 종류 · 변환 편집, 좌우 대칭, 검증, 되돌리기, 파일 읽기 · 쓰기. ImGui 와 씬을 모릅니다.
 * @details 편집 대상은 사람이 고치는 원본 파일이다(조립 결과가 아니다). 편집은 모두 `SocketSet` 을 직접 고치고, 편집 직전 표를 되돌리기 기록에 넣는다.
 *          저장은 `SocketSet::saveToString` 이며 적은 필드만 쓰므로(`SocketFieldBit`), 값을 고치는 편집은 그 필드의 비트를 함께 켠다.
 *          이름을 바꾸면 다른 소켓의 후보 목록(`_listFallback`)이 따라간다. 부모 본 이름 검증은 본 목록(`setBoneNames`)이 있을 때만 한다.
 *          파일을 쓰면 핫 리로드가 같은 파일을 다시 읽는다 — 편집 중 다시 읽기와 겨루지 않게 하는 것(저장 직후 감시 무시 한 번)은 패널 쪽 일이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Undo/EditorDocumentState.h"

#include "Engine/World/Character/Socket/SocketSet.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/MirrorNameRules.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /**
     * @class SocketEditModel
     * @brief 소켓 표 하나와 그 편집 기록입니다.
     */
    class SocketEditModel
    {
    public:
        using InteractionDelegate = EditorDocumentState<SocketSet>::InteractionDelegate;

        /**
         * @brief 되돌리기를 @p stack(캐릭터 편집 창의 문서 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param readInteraction 위젯 · 기즈모를 끄는 중인지 읽습니다. 끄는 동안의 편집은 한 단계다(`flushEdit` 가 놓은 뒤 올린다). 묶지 않으면 편집마다 한 단계다.
         */
        explicit SocketEditModel( CommandStack& stack, InteractionDelegate readInteraction = {} );

        /** @brief 소켓 종류 표를 정합니다. 종류를 고르거나 검증할 때 이 표를 봅니다. 비어 있으면 종류 검증을 하지 않습니다. */
        void setTypeTable( const SocketTypeTable& types )
        {
            _types       = types;
            _bIssueFresh = SW_FALSE;
        }
        /** @brief 부모로 쓸 수 있는 본 이름을 정합니다. 비어 있으면 부모 이름을 검증하지 않습니다. 가상 본은 따로 인정합니다. */
        void setBoneNames( const vector<hashed_string>& listBoneName )
        {
            _listBoneName = listBoneName;
            _bIssueFresh  = SW_FALSE;
        }
        void setMirrorRules( const MirrorNameRules& rules ) { _mirrorRules = rules; }
        void setMirrorAxis( CoordinateAxis axis ) { _mirrorAxis = axis; }

        const SocketTypeTable& getTypeTable() const { return _types; }
        const MirrorNameRules& getMirrorRules() const { return _mirrorRules; }
        CoordinateAxis         getMirrorAxis() const { return _mirrorAxis; }

        // --- 읽기 · 쓰기 ---------------------------------------------------------------------------------------------

        /** @brief XML 텍스트에서 읽어 현재 내용을 바꿉니다. 실패하면 현재 내용을 그대로 두고 false 입니다. 성공하면 기록을 지우고 "저장된 상태" 로 맞춥니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 파일을 이 모델의 종류 표로 @p outSockets 에 읽습니다. 열린 표는 그대로이고, 파일이 없거나 읽지 못하면 false 입니다. */
        [[nodiscard]] bool readFile( const DiskPath& absolutePath, SocketSet& outSockets ) const;
        /** @brief 읽은 표 @p sockets 로 바꿉니다. 기록을 지우고 "저장된 상태" 로 맞춥니다. */
        void applyLoaded( SocketSet&& sockets );
        /** @brief 새 문서로 비웁니다. 기록을 지우고 "저장된 상태" 로 맞춥니다. */
        void clear();
        /** @brief 현재 내용을 XML 텍스트로 씁니다. */
        string saveToString() const { return _sockets.saveToString(); }
        /** @brief 파일에 씁니다. 성공하면 "저장된 상태" 로 맞춥니다(되돌리기 기록은 유지). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& path );
        /** @brief 편집을 버리고 마지막으로 읽거나 저장한 상태로 돌아갑니다(창의 "Don't Save"). 기록을 지웁니다. 그 글을 다시 읽지 못하면 그대로 두고 false 입니다. */
        [[nodiscard]] bool revertToSaved() { return loadFromDetachedText( string( _state.getSaved() ), "(saved socket state)" ); }

        // --- 조회 ----------------------------------------------------------------------------------------------------

        const SocketSet& getSockets() const { return _sockets; }
        /** @brief 소켓 표가 바뀔 때마다 오르는 세대입니다(편집 · 되돌리기 · 다시 하기 · 읽기 · 비우기). 표를 풀어 둔 쪽이 같은 세대면 다시 풀지 않는다. */
        uint32           getRevision() const { return _revision; }
        const SocketDef* findSocket( const hashed_string& name ) const { return _sockets.findSocket( name ); }
        /** @brief 저장 지점 뒤에 이 파일의 편집이 있으면 true 입니다(편집 단계 번호 — 창 스택의 다른 파일 편집과 가른다). */
        bool isUnsaved() const;
        /**
         * @brief 문제를 한 줄씩 모은 목록입니다(영어 문장). 모르는 종류, 없는 부모(본 목록이 있을 때), 없는 후보 이름이 해당하며 비면 문제가 없습니다.
         * @details 표 세대(`getRevision`) · 종류 표 · 본 목록이 바뀐 뒤 첫 호출에만 검사하고 그 밖은 지난 결과를 돌려준다 — 소켓 탭이 프레임마다 부른다(검사는 소켓 수 × 본 수의 선형 탐색이다).
         */
        const vector<string>& pollIssues();

        // --- 편집 ----------------------------------------------------------------------------------------------------
        // 실패하면 표를 바꾸지 않고 되돌리기 기록도 남기지 않은 채 이유(`Error`)를 돌려줍니다.
        // 위젯 · 기즈모 끌기 한 번은 되돌리기 한 단계입니다(생성자의 읽기 함수가 정한다).

        [[nodiscard]] expected<void> addSocket( const hashed_string& name, const hashed_string& parent, const hashed_string& type );
        [[nodiscard]] expected<void> removeSocket( const hashed_string& name );
        /** @brief 이름을 바꿉니다. 다른 소켓의 후보 목록에 있는 옛 이름도 새 이름으로 바꿉니다. 표 안의 순서는 유지합니다. */
        [[nodiscard]] expected<void> renameSocket( const hashed_string& oldName, const hashed_string& newName );
        [[nodiscard]] expected<void> setParent( const hashed_string& name, const hashed_string& parent );
        [[nodiscard]] expected<void> setType( const hashed_string& name, const hashed_string& type );
        [[nodiscard]] expected<void> setTranslation( const hashed_string& name, const float3& translation );
        /** @brief 회전을 도(피치 · 요 · 롤, 파일의 `rotation` 과 같은 배치)로 정합니다. */
        [[nodiscard]] expected<void> setRotationDegrees( const hashed_string& name, const float3& degrees );
        [[nodiscard]] expected<void> setScale( const hashed_string& name, const float3& scale );
        /**
         * @brief 뷰포트 기즈모가 놓은 유닛 공간 자리 @p unitTransform 을 부모(@p parentUnitTransform, `SocketSet::tryComputeParentTransform`) 기준 로컬로 되돌려 위치 · 회전 · 크기를 한 번에 씁니다.
         * @details 세 칸을 한 편집으로 쓴다(칸마다 따로 쓰면 끌지 않는 호출에서 세 단계가 된다). 크기가 그대로면 크기 칸을 적지 않는다(적은 칸만 저장한다).
         *          프리뷰 오브젝트가 아니라 소켓 데이터를 고치므로 저장 · 다시 읽기 뒤에도 같은 자리다.
         */
        [[nodiscard]] expected<void> setUnitTransform( const hashed_string& name, const float4x4& unitTransform, const float4x4& parentUnitTransform );
        [[nodiscard]] expected<void> setPreviewMesh( const hashed_string& name, string_view previewMesh );
        [[nodiscard]] expected<void> setAnchor( const hashed_string& name, SocketAnchor anchor );
        [[nodiscard]] expected<void> setFallback( const hashed_string& name, const vector<hashed_string>& listFallback );
        /**
         * @brief 소켓의 반대편 짝을 만들거나(없으면) 맞춥니다(있으면). 이름은 규칙 표로, 부모 본은 같은 규칙으로 반대편 이름이 있으면 그것을(없으면 같은 부모를),
         *        위치 · 회전은 대칭 축으로 뒤집어 씁니다. 종류 · 크기 · 미리보기 · 앵커 · 후보는 그대로 옮기고 후보 이름도 반대편으로 바꿉니다.
         * @return 짝 소켓의 이름입니다.
         * @details 이름에 짝 토큰이 없는 소켓(가운데)은 대칭할 수 없어 실패합니다. 짝 이름이 원본 자신이 되는 경우는 없다(토큰이 서로 다르다).
         */
        [[nodiscard]] expected<hashed_string> mirrorSocket( const hashed_string& name );
        /** @brief 쥔 끄는 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit() { _state.flush(); }

        // 되돌리기는 창 스택의 undo · redo 하나다(Ctrl+Z · History 창 · 단추). 모델에 두면 창 스택 맨 위(다른 파일의 편집일 수 있다)를 되돌린다.

    private:
        /** @brief 소켓 @p socket 을 표에 넣는 편집입니다(같은 이름이면 바꾼다). @p label 은 되돌리기 이름입니다. */
        void commitSocket( string_view label, const SocketDef& socket );
        /** @brief 소켓 목록을 통째로 바꾸는 편집입니다(`replaceSockets`). */
        void commitSockets( string_view label, const vector<SocketDef>& listSocket );
        /** @brief 값을 고친 사본 @p socket 에 @p fieldBit 를 켜고 표에 넣는 편집입니다(적은 칸만 저장한다). */
        void commitField( string_view label, SocketDef socket, SocketFieldBit fieldBit );
        /** @brief 소켓 @p name 의 사본을 @p mutate 로 고치고 `commitField` 합니다. 없는 소켓이면 오류입니다(정의는 .cpp, 그 TU 에서만 부른다). */
        template <typename TMutate>
        expected<void> editField( const hashed_string& name, string_view label, SocketFieldBit fieldBit, TMutate&& mutate );
        /** @brief 이름의 소켓 사본입니다. 없으면 오류입니다. */
        [[nodiscard]] expected<SocketDef> copySocket( const hashed_string& name ) const;
        /** @brief 소켓 목록을 통째로 바꿉니다(가상 본은 유지). */
        void replaceSockets( const vector<SocketDef>& listSocket );
        bool isParentAllowed( const hashed_string& parent ) const;
        bool isTypeAllowed( const hashed_string& type ) const;

    private:
        using CaptureDelegate = EditorDocumentState<SocketSet>::CaptureDelegate;
        using ApplyDelegate   = EditorDocumentState<SocketSet>::ApplyDelegate;
        using MeasureDelegate = EditorDocumentState<SocketSet>::MeasureDelegate;

    private:
        SocketSet                      _sockets;
        SocketTypeTable                _types;
        MirrorNameRules                _mirrorRules;
        vector<hashed_string>          _listBoneName;
        EditorDocumentState<SocketSet> _state; ///< 저장한 글 · 되돌리기
        CoordinateAxis                 _mirrorAxis;
        uint32                         _revision;        ///< `_sockets` 를 바꾸는 곳(편집 · 되돌리기 apply · 읽기 · 비우기)마다 올린다
        uint32                         _issueRevision;   ///< `_listIssue` 를 낸 `_revision`
        vector<string>                 _listIssue;       ///< `pollIssues` 의 지난 결과
        uint8                          _bIssueFresh : 1; ///< `_listIssue` 가 지금 종류 표 · 본 목록으로 낸 것이다(둘을 바꾸면 내린다)
    };
} // namespace sw::editor
