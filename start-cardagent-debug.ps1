param(
    [string]$Workspace = "e:\Projects\CardAgent",
    [ValidateSet("runtime", "asr", "tts", "ble-echo", "ble-voice-bridge", "ble-handshake-test")]
    [string]$Service = "runtime",
    [switch]$Interactive,
    [string]$Prompt,
    [ValidateSet("auto", "plan-execute", "react")]
    [string]$Mode = "auto",
    [ValidateSet("terminal", "markdown", "plain")]
    [string]$OutputFormat = "terminal",
    [ValidateSet("auto", "on", "off")]
    [string]$PromptRewrite = "auto",
    [string]$AudioPath,
    [string]$Text = "Hello from CardAgent runtime. This is a Groq text to speech debug run.",
    [string]$OutputPath,
    [string]$DeviceName = "CardAgent",
    [string]$DeviceAddress,
    [double]$RuntimeSeconds = 0,
    [double]$ScanTimeout = 8,
    [string]$Language,
    [string]$Voice,
    [string]$Model
)

Set-Location -LiteralPath $Workspace

$dotenvPath = Join-Path $Workspace ".env"
if (Test-Path $dotenvPath) {
    Get-Content -Encoding UTF8 $dotenvPath | ForEach-Object {
        $line = $_.Trim()
        if (-not $line -or $line.StartsWith("#") -or -not $line.Contains("=")) {
            return
        }

        $parts = $line.Split("=", 2)
        $key = $parts[0].Trim()
        $value = $parts[1].Trim()
        if (-not $key) {
            return
        }

        if ($value.Length -ge 2) {
            $first = $value.Substring(0, 1)
            $last = $value.Substring($value.Length - 1, 1)
            if (($first -eq '"' -and $last -eq '"') -or ($first -eq "'" -and $last -eq "'")) {
                $value = $value.Substring(1, $value.Length - 2)
            }
        }

        [System.Environment]::SetEnvironmentVariable($key, $value, "Process")
    }
}

$pythonCommand = (Get-Command python -ErrorAction Stop).Source
$argsList = @()

switch ($Service) {
    "runtime" {
        $argsList += @(
            "-m", "runtime.host.app",
            "--workspace", $Workspace,
            "--mode", $Mode,
            "--output-format", $OutputFormat,
            "--prompt-rewrite", $PromptRewrite
        )
        if ($Interactive) {
            $argsList += "--interactive"
        }
        if ($Prompt) {
            $argsList += @("--prompt", $Prompt)
        }
    }
    "asr" {
        if (-not $AudioPath) {
            throw "Service 'asr' requires -AudioPath."
        }
        $argsList += @("-m", "runtime.host.bridge.groq_asr", $AudioPath)
        if ($Language) {
            $argsList += @("--language", $Language)
        }
        if ($Model) {
            $argsList += @("--model", $Model)
        }
    }
    "tts" {
        $resolvedOutput = if ($OutputPath) { $OutputPath } else { "runtime/data/cache/groq-tts-test.wav" }
        $argsList += @("-m", "runtime.host.bridge.groq_tts", "--text", $Text, "--output", $resolvedOutput)
        if ($Voice) {
            $argsList += @("--voice", $Voice)
        }
        if ($Model) {
            $argsList += @("--model", $Model)
        }
    }
    "ble-echo" {
        $argsList += @("-m", "runtime.host.bridge.ble_echo", "--name", $DeviceName, "--scan-timeout", "$ScanTimeout")
        if ($DeviceAddress) {
            $argsList += @("--address", $DeviceAddress)
        }
        if ($RuntimeSeconds -gt 0) {
            $argsList += @("--runtime-seconds", "$RuntimeSeconds")
        }
    }
    "ble-voice-bridge" {
        $argsList += @("-m", "runtime.host.bridge.ble_voice_bridge", "--name", $DeviceName, "--scan-timeout", "$ScanTimeout")
        if ($DeviceAddress) {
            $argsList += @("--address", $DeviceAddress)
        }
        if ($AudioPath) {
            $argsList += @("--audio-path", $AudioPath)
        }
        if ($RuntimeSeconds -gt 0) {
            $argsList += @("--runtime-seconds", "$RuntimeSeconds")
        }
        if ($Prompt) {
            $argsList += @("--prompt", $Prompt)
        }
        if ($Language) {
            $argsList += @("--language", $Language)
        }
        if ($Model) {
            $argsList += @("--asr-model", $Model, "--tts-model", $Model)
        }
        if ($Voice) {
            $argsList += @("--voice", $Voice)
        }
    }
    "ble-handshake-test" {
        $argsList += @("-m", "runtime.host.bridge.ble_handshake_test", "--name", $DeviceName, "--scan-timeout", "$ScanTimeout")
        if ($DeviceAddress) {
            $argsList += @("--address", $DeviceAddress)
        }
        if ($Prompt) {
            $argsList += @("--text", $Prompt)
        }
    }
}

$filteredArgs = @()
foreach ($item in $argsList) {
    if ($null -eq $item) {
        continue
    }
    $text = [string]$item
    if ($text.Length -eq 0) {
        continue
    }
    $filteredArgs += $text
}

& $pythonCommand @filteredArgs
exit $LASTEXITCODE
