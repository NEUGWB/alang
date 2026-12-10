# alang Language Support

This directory is a declarative VS Code extension for `.al` source files. It provides TextMate syntax highlighting,
line comments, bracket pairing, automatic closing, and basic brace indentation. It does not contain extension code or
language-server features.

For local development on Windows, link this directory into VS Code's extension directory and reload the editor:

```powershell
$source = Resolve-Path .\editors\vscode
$target = Join-Path $env:USERPROFILE '.vscode\extensions\alang-language-support-0.1.0'
New-Item -ItemType Junction -Path $target -Target $source
```

Run `Developer: Reload Window` after creating or changing the extension. Use
`Developer: Inspect Editor Tokens and Scopes` to inspect the TextMate scopes applied to source text.

The keyword and operator patterns mirror the tables at the top of `src/alang/token.h` and must be updated when those
tables change.
