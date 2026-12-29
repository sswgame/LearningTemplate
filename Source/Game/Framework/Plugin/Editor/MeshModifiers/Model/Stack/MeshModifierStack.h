/**
 * @file MeshModifierStack.h
 * @brief 순서가 있는 메시 모디파이어 목록과 그 저장 문서(`<메시>.modifiers.json`)를 다룹니다. ImGui 와 씬을 모릅니다.
 * @details 저장 문서는 모디파이어마다 종류 id · 이름 · 켜짐 · 기즈모 · 매개변수(선언 이름 → 값) · 추가 상태를 적는다.
 *          읽을 때는 id 로 레지스트리에서 만들고 아는 이름의 값만 채운다 — 모르는 id 는 경고하고 건너뛰고, 모르는 매개변수 이름은 버린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

namespace sw
{
    class AbsolutePath;
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    /**
     * @class MeshModifierStack
     * @brief 모디파이어를 위(0 번)에서 아래로 차례로 겁니다. 순서를 바꾸면 결과가 달라집니다(예: 비틀고 휘기 ≠ 휘고 비틀기).
     */
    class MeshModifierStack
    {
    public:
        /** @brief 저장 문서의 형식 버전입니다. */
        static constexpr uint32 kVersion = 0;
        /** @brief 사이드카 문서의 확장자입니다(`<메시 이름>.modifiers.json`). */
        static constexpr string_view kSidecarExtension = ".modifiers.json";
        /** @brief 베이크 결과 메시 이름에 붙는 접미입니다(`<메시 이름>_modified.mesh`). */
        static constexpr string_view kBakedSuffix = "_modified";

        MeshModifierStack();

        /** @brief id 의 기본값 모디파이어를 맨 아래에 더하고 그 번호를 반환합니다. 모르는 id 면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addModifier( string_view typeID );
        /** @brief 번호의 모디파이어를 뺍니다. 범위 밖이면 false 입니다. */
        [[nodiscard]] bool removeModifier( int32 index );
        /** @brief 한 칸 위(먼저 걸리는 쪽)로 옮깁니다. 맨 위거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool moveUp( int32 index );
        /** @brief 한 칸 아래로 옮깁니다. 맨 아래거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool moveDown( int32 index );
        void               clear();

        /**
         * @brief 켜진 모디파이어를 차례로 겁니다. 법선 재계산을 고르면 끝에 면 법선으로 다시 만듭니다.
         * @details 메시는 제자리에서 바뀐다 — 모디파이어마다 새 정점 배열을 잡지 않는다(각 모디파이어도 정점 배열을 제자리에서 덩어리로 나눠 병렬로 고친다).
         */
        void apply( MeshModifierMesh& inoutMesh, const MeshModifierEvaluation& evaluation ) const;

        /**
         * @brief `apply` 를 나눠 겁니다 — 켜진 모디파이어 중 [@p firstIndex, @p endIndex) 만 겁니다. 법선 재계산과 스택 입력 복사는 하지 않습니다.
         * @details 앞부분 결과를 캐시해 뒷부분만 다시 거는 쪽(에디터 세션)이 쓴다. `needsStackInputPosition` 이면 부르는 쪽이 스택 입력(첫 모디파이어 전) 위치를
         *          `_pListStackInputPosition` 에 넣고, 마지막 구간 뒤에 `finishApply` 를 부른다. 그러면 결과는 `apply` 한 번과 비트 단위로 같다.
         */
        void applyRange( MeshModifierMesh& inoutMesh, const MeshModifierEvaluation& evaluation, int32 firstIndex, int32 endIndex ) const;
        /** @brief 켜진 모디파이어 중 스택 입력 위치(`needsOriginalPosition`)가 필요한 것이 있으면 true 입니다. */
        bool needsStackInputPosition() const;
        /** @brief 모든 구간을 건 뒤의 마무리(법선 재계산을 고르면 면 법선으로 다시 만든다)입니다. */
        void finishApply( MeshModifierMesh& inoutMesh ) const;

        /** @brief 저장 문서(JSON 글)를 만듭니다. @p indent 가 음수면 한 줄입니다. 이름 · 글 매개변수에 잘못된 UTF-8 이 있으면 오류입니다(`JSONDocument::dump`). */
        [[nodiscard]] expected<string> makeJSONText( int32 indent = 2 ) const;
        /** @brief 위에서 @p endIndex 개 모디파이어만 담은 한 줄 저장 글입니다. 같은 글이면 그 구간을 건 결과가 같아 앞부분 결과 캐시의 열쇠로 씁니다. 실패 규칙은 위와 같습니다. */
        [[nodiscard]] expected<string> makePrefixJSONText( int32 endIndex ) const;
        /** @brief 저장 문서를 읽습니다. 문서가 틀리면 false 이고 스택은 부르기 전 그대로입니다. 모르는 종류는 경고하고 건너뜁니다. */
        [[nodiscard]] bool readJSONText( string_view jsonText );
        /** @brief 절대 경로에 저장합니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 절대 경로에서 읽습니다. */
        [[nodiscard]] bool loadFromFile( const DiskPath& absolutePath );

        /** @brief 메시 경로(`.../x.mesh`)에 맞는 사이드카 경로(`.../x.modifiers.json`)입니다. */
        static string makeSidecarPath( string_view meshPath );
        /** @brief 메시 경로에 맞는 베이크 결과 경로(`.../x_modified.mesh`)입니다. */
        static string makeBakedMeshPath( string_view meshPath );

        int32               getModifierCount() const { return static_cast<int32>( _listModifier.size() ); }
        MeshModifier*       findModifier( int32 index );
        const MeshModifier* findModifier( int32 index ) const;
        bool                isRecomputingNormals() const { return _bRecomputeNormals; }
        void                setRecomputingNormals( bool bRecompute ) { _bRecomputeNormals = bRecompute; }

    private:
        /** @brief 이미 만든 모디파이어를 맨 아래에 더하고 그 번호를 반환합니다. nullptr 이면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addModifier( unique_ptr<MeshModifier> modifier );

    private:
        vector<unique_ptr<MeshModifier>> _listModifier;
        uint8                            _bRecomputeNormals : 1;
    };
} // namespace sw::editor
