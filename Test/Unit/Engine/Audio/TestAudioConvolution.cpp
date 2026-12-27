// AudioConvolutionTest — 컨볼루션 리버브가 쓰는 FFT 의 왕복과 임펄스 스펙트럼(임펄스 응답 파일을 읽는 리버브 케이스는 남긴다).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Audio/DSP/AudioFFT.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAudioConvolution )

/**
 * @brief [AudioConvolutionTest] FFT 를 갔다 오면 원래 값이고, 임펄스(첫 샘플 1)의 스펙트럼은 모든 빈이 1 이다
 */
SW_TEST_CASE( AudioConvolutionTest, FFTRoundTripsAndTransformsAnImpulse )
{
    sw::AudioFFT fft;
    SW_REQUIRE_TRUE( fft.initialize( 64 ) );
    SW_EXPECT_FALSE( fft.initialize( 48 ) ); // 2 의 거듭제곱이 아니다
    SW_REQUIRE_TRUE( fft.initialize( 64 ) );

    sw::AudioComplex dataArray[64]{};
    sw::AudioComplex originalArray[64]{};
    for ( uint32 index = 0; index < 64; ++index )
    {
        dataArray[index]._real = sw::MathUtil::sin( static_cast<float32>( index ) * 0.37f ) + 0.25f * static_cast<float32>( index % 5 );
        originalArray[index]   = dataArray[index];
    }
    fft.forward( dataArray );
    fft.inverse( dataArray );
    for ( uint32 index = 0; index < 64; ++index )
    {
        SW_EXPECT_NEAR( originalArray[index]._real, dataArray[index]._real, 1e-4f );
        SW_EXPECT_NEAR( 0.0f, dataArray[index]._imaginary, 1e-4f );
    }

    sw::AudioComplex impulses[64]{};
    impulses[0]._real = 1.0f;
    fft.forward( impulses );
    for ( const sw::AudioComplex& bin : impulses )
    {
        SW_EXPECT_NEAR( 1.0f, bin._real, 1e-5f );
        SW_EXPECT_NEAR( 0.0f, bin._imaginary, 1e-5f );
    }
}

SW_TEST_FILE_END()
