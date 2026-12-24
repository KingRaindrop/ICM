# Self-signed builds are opt-in. Pin the certificate without installing a trust
# anchor or changing the policy for ordinary Authenticode releases.
function Assert-ICMSelfSigner($Certificate, [string]$SignThumbprint) {
    if ($PSVersionTable.PSVersion -lt [version]'7.4') { throw 'Self-signed checks require PowerShell 7.4 or newer' }
    if (!$Certificate -or $Certificate.Thumbprint -ine $SignThumbprint -or
        $Certificate.Subject -cne $Certificate.Issuer -or
        [DateTime]::Now -lt $Certificate.NotBefore -or [DateTime]::Now -gt $Certificate.NotAfter) {
        throw 'Unexpected or expired self-signed certificate'
    }
    $eku = $Certificate.Extensions['2.5.29.37']
    if (!$eku -or '1.3.6.1.5.5.7.3.3' -notin $eku.EnhancedKeyUsages.Value) { throw 'Code signing EKU missing' }
}

function Assert-ICMFileSignature {
    param([Parameter(Mandatory)][string]$Path,
          [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$SignThumbprint,
          [switch]$SelfSigned, [switch]$RequireTimestamp)
    $sig = Get-AuthenticodeSignature -LiteralPath $Path
    if (!$sig.SignerCertificate -or $sig.SignerCertificate.Thumbprint -ine $SignThumbprint -or
        $sig.SignatureType -ne 'Authenticode' -or ($RequireTimestamp -and !$sig.TimeStamperCertificate)) {
        throw "Invalid Authenticode signer or timestamp: $Path"
    }
    if (!$SelfSigned) {
        if ($sig.Status -ne 'Valid') { throw "Invalid Authenticode signature: $Path" }
        return
    }
    if ($RequireTimestamp) { throw 'Self-signed verification cannot assert a trusted timestamp' }
    Assert-ICMSelfSigner $sig.SignerCertificate $SignThumbprint
    if ($sig.Status -notin @('Valid','UnknownError','NotTrusted')) { throw "Bad file signature: $($sig.Status)" }

    # Verify the signature and SHA-256 image digest independently of the trust
    # store. Restrict this path to the single-signature PE32+ layout we ship.
    $file = Get-Item -LiteralPath $Path
    if ($file.Length -gt 128MB -or $file.Length -lt 512) { throw 'Unexpected PE size' }
    $data = [IO.File]::ReadAllBytes($file.FullName)
    $nt = [BitConverter]::ToInt32($data,60)
    $opt = $nt + 24
    $checksum = $opt + 64
    $directory = $opt + 112 + 8 * 4
    if ($nt -lt 64 -or [BitConverter]::ToUInt32($data,$nt) -ne 0x4550 -or
        [BitConverter]::ToUInt16($data,$opt) -ne 0x20b) { throw 'Expected PE32+' }
    $offset = [BitConverter]::ToUInt32($data,$directory)
    $size = [BitConverter]::ToUInt32($data,($directory+4))
    if ($offset -le $directory+8 -or $size -lt 16 -or $offset+$size -ne $data.Length -or
        [BitConverter]::ToUInt32($data,$offset) -ne $size -or
        [BitConverter]::ToUInt32($data,($offset+4)) -ne 0x00020200) { throw 'Invalid certificate table' }
    $payload = [byte[]]::new($size-8)
    [Array]::Copy($data,($offset+8),$payload,0,$payload.Length)
    $cms = [Security.Cryptography.Pkcs.SignedCms]::new()
    $cms.Decode($payload)
    if ($cms.ContentInfo.ContentType.Value -ne '1.3.6.1.4.1.311.2.1.4' -or $cms.SignerInfos.Count -ne 1 -or
        $cms.SignerInfos[0].DigestAlgorithm.Value -ne '2.16.840.1.101.3.4.2.1' -or
        $cms.SignerInfos[0].Certificate.Thumbprint -ine $SignThumbprint) { throw 'Unexpected Authenticode CMS' }
    $cms.CheckSignature($true)
    $reader = [System.Formats.Asn1.AsnReader]::new([ReadOnlyMemory[byte]]::new($cms.ContentInfo.Content),'DER')
    $content = $reader.ReadSequence()
    $reader.ThrowIfNotEmpty()
    [void]$content.ReadSequence()
    $digestInfo = $content.ReadSequence()
    $content.ThrowIfNotEmpty()
    if ($digestInfo.ReadSequence().ReadObjectIdentifier() -ne '2.16.840.1.101.3.4.2.1') { throw 'Expected SHA-256' }
    $expected = $digestInfo.ReadOctetString()
    $digestInfo.ThrowIfNotEmpty()
    $hash = [Security.Cryptography.IncrementalHash]::CreateHash('SHA256')
    try {
        $hash.AppendData($data,0,$checksum)
        $hash.AppendData($data,($checksum+4),($directory-$checksum-4))
        $hash.AppendData($data,($directory+8),($offset-$directory-8))
        if ([Convert]::ToHexString($hash.GetHashAndReset()) -cne [Convert]::ToHexString($expected)) {
            throw "Authenticode image digest mismatch: $Path"
        }
    } finally { $hash.Dispose() }
}
