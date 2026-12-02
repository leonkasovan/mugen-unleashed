<#
.SYNOPSIS
    Turns tools/motifui.html into the C string literal that tools/motifui.c
    compiles in as MOTIFUI_PAGE.

.DESCRIPTION
    The page is embedded rather than read from disk so the helper works from any
    working directory and cannot be pointed at a different page by a stray file
    sitting next to the executable.

    This is the Windows-only build's embedder. It exists as PowerShell rather
    than a shell script because the motif editor is a Windows-only feature and
    its build must not depend on a POSIX shell.

    Escaping: backslash and double quote are the only two characters that can
    end a C string literal early, so those are escaped and everything else is
    emitted as UTF-8 bytes. Non-ASCII text in the page is therefore preserved
    byte for byte.

.PARAMETER InputHtml
    The page to embed (default: tools\motifui.html beside this script).

.PARAMETER OutputHeader
    The generated header (default: build\motifui_page.h next to the repository).

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools/embed_motifui.ps1 `
        -InputHtml tools\motifui.html -OutputHeader build\motifui_page.h
#>
[CmdletBinding()]
param(
    [string] $InputHtml,
    [string] $OutputHeader
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $InputHtml) { $InputHtml = Join-Path $Root 'tools\motifui.html' }
if (-not $OutputHeader) { $OutputHeader = Join-Path $Root 'build\motifui_page.h' }

if (-not [System.IO.Path]::IsPathRooted($InputHtml)) { $InputHtml = Join-Path $Root $InputHtml }
if (-not [System.IO.Path]::IsPathRooted($OutputHeader)) { $OutputHeader = Join-Path $Root $OutputHeader }

if (-not (Test-Path -LiteralPath $InputHtml)) {
    Write-Error "embed_motifui: $InputHtml not found"
    exit 1
}

$dir = Split-Path -Parent $OutputHeader
if ($dir -and -not (Test-Path -LiteralPath $dir)) {
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
}

# Read as UTF-8 and split on any newline style, so a CRLF checkout and an LF
# checkout produce the same C literal.
$text = [System.IO.File]::ReadAllText($InputHtml, [System.Text.Encoding]::UTF8)
$lines = $text -split "\r\n|\r|\n"

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine("/* Generated from $InputHtml by tools/embed_motifui.ps1 -- do not edit. */")
[void]$sb.AppendLine('#ifndef MOTIFUI_PAGE_H')
[void]$sb.AppendLine('#define MOTIFUI_PAGE_H')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('static const char MOTIFUI_PAGE[] =')
foreach ($line in $lines) {
    $escaped = $line.Replace('\', '\\').Replace('"', '\"')
    [void]$sb.AppendLine("  `"$escaped\n`"")
}
[void]$sb.AppendLine(';')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('#endif')

# UTF-8 without a BOM: a BOM at the start of a header is seen by some compilers
# as a stray character before the first token.
[System.IO.File]::WriteAllText($OutputHeader, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))

Write-Host "  EMBED   $OutputHeader"
