bool IsSky(float depth)
{
    return depth >= max(screen.w, kSkyLeastDepth);
}

float ShareOfTheOwnCharacter(float2 pixel, float depth)
{
    float share = 0.0;
    [branch] if (KeepsTheCharacterApart() && all(pixel >= rayCharacterBox.xy) && all(pixel <= rayCharacterBox.zw) &&
                 depth <= screen.w)
    {
        float3 fromFeet = RayAtUnitDepth(pixel / screen.xy) * ForwardDistance(depth) - rayCharacter.xyz;
        float away = dot(fromFeet.xy, fromFeet.xy);
        float highestGround = rayCharacterHeights.x + rayCharacterHeights.z * sqrt(away);
        bool within = away <= rayCharacter.w && fromFeet.z <= rayCharacterHeights.y;
        share = within ? saturate((fromFeet.z - highestGround) * rayCharacterHeights.w) : 0.0;
    }
    return share;
}
