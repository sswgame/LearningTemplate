/**
 * @file PairedAnimationSessionSnapshot.h
 * @brief 돌고 있는 페어드 애니메이션 세션의 결정적 상태입니다. 서버가 복제하고, 클라이언트가 늦게 들어오거나 롤백한 뒤 같은 세션을 이어 받는 데 씁니다.
 * @details 세션 상태는 (에셋, 바인딩, 역할마다 진입 시 앵커 시각, 알림 커서, 앵커 시각)으로 정해집니다.
 *          이 구조체는 에셋과 바인딩을 뺀 나머지입니다. 에셋 경로와 역할에 해당하는 오브젝트 id 는 네트워크 계층이 따로 복제하고,
 *          클라이언트는 그것으로 바인딩을 만들어 `PairedAnimationSystem::restoreSession` 에 넘깁니다.
 *          "마지막 갱신 때의 상태"입니다. 앵커 시각은 그 갱신이 읽은 값(그 프레임 평가 전)이고, 알림 커서는 그 갱신이 낸 알림까지 셉니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum PairedAnimationRoleStage
     * @brief 역할 하나의 실행 단계입니다. 복제 칸(`PairedAnimationRoleSnapshot::_stage`)이라 등록 열거자 밖 값은 읽기가 거절한다.
     */
    ENUM()
    enum class PairedAnimationRoleStage : uint8
    {
        Unbound = 0, ///< 바인딩이 없는 선택 역할
        Waiting,     ///< 바인딩은 있고 `start` 를 기다립니다.
        Playing,
        Exited,
    };
} // namespace sw

namespace sw
{
    /** @brief 역할 하나의 복제 상태입니다. 인덱스는 에셋의 역할 인덱스와 같습니다. 칸 선언(`Replicated` · 범위)이 곧 바이트다. */
    REFLECT()
    struct PairedAnimationRoleSnapshot
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -1000000, Max = 1000000 )
        float32 _entryAnchorTime{ 0.0f }; ///< 역할이 들어온 때의 앵커 시각입니다. `Playing` 일 때만 뜻이 있습니다. 범위는 NaN · 무한대를 거절하는 경계다

        PROPERTY( Replicated )
        PairedAnimationRoleStage _stage{ PairedAnimationRoleStage::Unbound };
    };
} // namespace sw

namespace sw
{
    /**
     * @struct PairedAnimationSessionSnapshot
     * @brief 세션 상태 하나입니다. 파일 머리말 참고.
     */
    REFLECT()
    struct SW_API PairedAnimationSessionSnapshot
    {
        REFLECT_BODY();

        static constexpr FormatDesc kFormat{ "SWPA" };
        static constexpr int32      kMaxRoleCount = 64; ///< 역할 수 상한(`_listRole` 의 `MaxCount`). 깨진 바이트가 큰 수를 말해도 그만큼 잡지 않는다

        PROPERTY( Replicated )
        uint32 _sessionID{ 0 };
        PROPERTY( Replicated, Min = -1000000, Max = 1000000 )
        float32 _anchorTime{ 0.0f }; ///< 범위는 NaN · 무한대를 거절하는 경계다
        PROPERTY( Replicated )
        uint32 _nextNotifyIndex{ 0 }; ///< 에셋의 알림 목록(시각 순서)에서 아직 내지 않은 첫 알림입니다.
        PROPERTY( Replicated, MaxCount = PairedAnimationSessionSnapshot::kMaxRoleCount )
        vector<PairedAnimationRoleSnapshot> _listRole{};

        /**
         * @brief 바이트로 씁니다. 머리(`kFormat`) 뒤에 칸 선언(`Replicated`)이 곧 바이트다(`ReplicatedLayout`). 읽는 쪽은 `readBytes` 입니다.
         * @return 시각이 유한하지 않거나 역할 수가 `kMaxRoleCount` 를 넘으면 false 이고 @p outBytes 는 비웁니다.
         */
        [[nodiscard]] bool writeBytes( vector<uint8>& outBytes ) const;
        /**
         * @brief `writeBytes` 가 쓴 바이트를 읽습니다. 값이 에셋에 맞는지는 읽지 않고, 복원(`restoreSession`)이 에셋과 함께 검사합니다.
         * @return 머리의 표 · 판이 다르거나, 바이트가 모자라거나, 역할 수가 남은 바이트보다 크거나, 값이 깨졌으면(유한하지 않은 시간 · uint32 를 넘는 번호) `Invalid` 이고 @p outSnapshot 을 비웁니다.
         */
        [[nodiscard]] static ReadResult readBytes( const vector<uint8>& bytes, PairedAnimationSessionSnapshot& outSnapshot );
    };
} // namespace sw
