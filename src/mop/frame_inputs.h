#pragma once

namespace mop
{
constexpr unsigned kFrameBufferBytes = 512;
constexpr unsigned kCameraBufferBytes = 1024;

struct FrameInputs
{
    float view[4][4] = {};
    float projection[4][4] = {};
    float camera[3] = {};
    float lightDirection[3] = {};
    float farFog[4] = {};
    float farFogColour[4] = {};
    float nearFog[4] = {};
    float nearFogColour[4] = {};
    bool valid = false;
};

void ExpectInputAspect(float aspect);
void OfferFrameBuffer(const unsigned char* mapped);
void OfferCameraBuffer(const unsigned char* mapped);
void LatchFrameInputs();
void FinishInputFrame();
const FrameInputs* InputsForSceneDepth();
}
