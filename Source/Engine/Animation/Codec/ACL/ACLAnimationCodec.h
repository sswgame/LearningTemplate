/**
 * @file ACLAnimationCodec.h
 * @brief ACL(Animation Compression Library 2.2) 백엔드입니다. ACL 과 RTM 헤더는 이 폴더의 .cpp 에서만 include 합니다.
 */
#pragma once
#include "Engine/Animation/Codec/IAnimationCodec.h"

namespace sw
{
    /**
     * @class ACLAnimationCodec
     * @brief 트랙을 ACL `vqvf` 변환 트랙으로 압축합니다. 블롭은 `acl::compressed_tracks` 바이트 그대로입니다.
     * @details ACL 이 하는 일은 다음과 같다. 회전은 smallest-three 로 양자화하고, 범위를 줄인 뒤 가변 비트율을 적용하고, 상수와 기본값 트랙을 제거하고, 계층을 따라 가상 정점 오차가
     *          `precision` 을 넘지 않는 선에서 비트를 줄인다(오차는 `shell_distance` 만큼 떨어진 정점으로 측정한다). 런타임은
     *          `decompression_context` 로 시각을 찾아 트랙마다 쓰개(writer)에 값을 넘긴다.
     *          Riot 의 스켈레탈 압축 글(최대 성분 버리기 48 비트, 오차 기준 키 줄이기 + Catmull-Rom, 재생 순서 키 정렬, 깊이별 허용 오차, joint pinning)은 따로 넣지 않는다.
     *          회전은 이미 최대 성분을 버린 가변 비트이고(`quatf_drop_largest_variable`), 오차를 모델 공간에서 재므로 조상의 오차가 끝 본의 기준에 든다(깊이별 문턱과 pinning 의 자리).
     *          표본이 균일해 어느 시각이든 바로 찾으므로 커서와 재생 순서 정렬이 필요 없다. 키를 더 줄이려면 `AnimationCodecSettings::_keyFrameStripThreshold` 를 쓴다.
     */
    class ACLAnimationCodec final : public IAnimationCodec
    {
    public:
        /** @brief 프로세스에 하나인 인스턴스입니다(상태가 없습니다). */
        static const ACLAnimationCodec& getInstance();

        AnimationCodecID   getID() const override { return AnimationCodecID::ACL; }
        const utf8*        getName() const override { return "acl"; }
        [[nodiscard]] bool compress( const AnimationRawClip& rawClip, const AnimationCodecSettings& settings, vector<uint8>& outBytes ) const override;
        [[nodiscard]] bool readTrackCount( const uint8* pBytes, size_t byteCount, uint32& outTrackCount ) const override;
        [[nodiscard]] bool sample( const uint8* pBytes, size_t byteCount, float32 time, Pose& outPose, const uint8* pTrackMask ) const override;
    };
} // namespace sw
