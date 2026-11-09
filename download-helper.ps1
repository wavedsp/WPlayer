# Shared by the build scripts: downloads a file, retrying transient failures.
# GitHub's release CDN sometimes answers 502/504, so one failed request must not
# break a clean build. The file is written to <Path>.part and only renamed when
# complete, so an interrupted download never looks like a corrupt cached file.
function Get-Download([string]$Url, [string]$Path, [int]$TimeoutSec = 180, [int]$Attempts = 5) {
    if (Test-Path -LiteralPath $Path) { return }
    $part = "$Path.part"
    for ($attempt = 1; ; $attempt++) {
        try {
            Invoke-WebRequest $Url -OutFile $part -UseBasicParsing -TimeoutSec $TimeoutSec
            Move-Item -LiteralPath $part -Destination $Path -Force
            return
        }
        catch {
            Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
            if ($attempt -ge $Attempts) { throw "Download failed after $Attempts attempts: $Url`n$($_.Exception.Message)" }
            $delay = 5 * $attempt
            Write-Warning "Download attempt $attempt of $Attempts failed ($($_.Exception.Message)); retrying in $delay s: $Url"
            Start-Sleep -Seconds $delay
        }
    }
}
