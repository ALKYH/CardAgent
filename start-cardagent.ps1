param(
    [string]$Workspace = "e:\Projects\CardAgent",
    [switch]$Interactive,
    [string]$Prompt,
    [ValidateSet("auto", "plan-execute", "react")]
    [string]$Mode = "auto",
    [ValidateSet("terminal", "markdown", "plain")]
    [string]$OutputFormat = "terminal",
    [ValidateSet("auto", "on", "off")]
    [string]$PromptRewrite = "auto"
)

$argsList = @(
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

python @argsList
