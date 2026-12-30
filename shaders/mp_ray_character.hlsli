bool IsSky(float depth)
{
    return depth >= max(screen.w, kSkyLeastDepth);
}

bool OnTheOwnCharacter(float2 pixel, float depth)
{
    bool own = false;
    [branch] if (KeepsTheCharacterApart() && all(pixel >= rayCharacterBox.xy) && all(pixel <= rayCharacterBox.zw) &&
                 depth <= screen.w)
    {
        float3 fromFocus = RayAtUnitDepth(pixel / screen.xy) * ForwardDistance(depth) - rayCharacter.xyz;
        own = dot(fromFocus.xy, fromFocus.xy) <= rayCharacter.w && fromFocus.z >= rayCharacterHeights.x &&
              fromFocus.z <= rayCharacterHeights.y;
    }
    return own;
}
