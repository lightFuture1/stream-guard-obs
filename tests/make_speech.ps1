$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$fixtureRoot = Join-Path $PSScriptRoot 'fixtures'
New-Item -ItemType Directory -Path $fixtureRoot -Force | Out-Null
$synthesizer = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $synthesizer.SelectVoice('Microsoft David Desktop')
    $synthesizer.SetOutputToWaveFile((Join-Path $fixtureRoot 'english.wav'))
    $synthesizer.Speak('Hello everyone. Today we are checking our microphone. Please say banana clearly. Now we continue speaking normally. The weather is lovely and everything is working.')
    $synthesizer.SetOutputToNull()
    $synthesizer.SelectVoice('Microsoft Irina Desktop')
    $synthesizer.SetOutputToWaveFile((Join-Path $fixtureRoot 'russian.wav'))
    $synthesizer.Speak('Всем привет. Сегодня мы проверяем работу микрофона. Я говорю слово банан. А теперь продолжаем обычный разговор. На улице хорошая погода и всё работает.')
    $synthesizer.SetOutputToNull()
} finally {
    $synthesizer.Dispose()
}
Write-Output 'Created local synthetic speech fixtures. No music and no microphone capture.'
