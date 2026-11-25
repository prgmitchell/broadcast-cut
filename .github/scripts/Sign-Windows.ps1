[CmdletBinding()]
param([Parameter(Mandatory)][string]$Path)

$ErrorActionPreference = 'Stop'
$binary = (Resolve-Path -LiteralPath $Path).Path
Import-Module ArtifactSigning -RequiredVersion 0.1.17 -ErrorAction Stop
Invoke-ArtifactSigning -Endpoint $env:AZURE_ARTIFACT_SIGNING_ENDPOINT `
    -CodeSigningAccountName $env:AZURE_ARTIFACT_SIGNING_ACCOUNT -CertificateProfileName $env:AZURE_ARTIFACT_SIGNING_PROFILE `
    -Files $binary -FileDigest SHA256 -TimestampRfc3161 'http://timestamp.acs.microsoft.com' -TimestampDigest SHA256 `
    -Description 'Broadcast Cut' -ExcludeEnvironmentCredential -ExcludeWorkloadIdentityCredential `
    -ExcludeManagedIdentityCredential -ExcludeSharedTokenCacheCredential -ExcludeVisualStudioCredential `
    -ExcludeVisualStudioCodeCredential -ExcludeAzurePowerShellCredential -ExcludeAzureDeveloperCliCredential `
    -ExcludeInteractiveBrowserCredential | Out-Host

$signature = Get-AuthenticodeSignature -LiteralPath $binary
if ($signature.Status -ne 'Valid' -or !$signature.TimeStamperCertificate -or
    $signature.SignerCertificate.GetNameInfo('SimpleName', $false) -cne 'MITCHELL SOFTWARE SOLUTIONS LLC') {
    throw "Signature, publisher, or timestamp verification failed for $binary."
}
