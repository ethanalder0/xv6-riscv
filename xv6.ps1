# Helper for running xv6 on Windows through Docker (image built from ./Dockerfile).
#
#   .\xv6.ps1 setup                         build the xv6-env Docker image (once)
#   .\xv6.ps1 qemu  [-Cpus 1] [-Sched RR|FCFS|PRIO|AGING] boot xv6 interactively (quit: Ctrl-a then x)
#   .\xv6.ps1 demo <topic>                  run a topic's demo, print it, save to results\<topic>.txt
#        topics: fcfs | bcache | banker | priority | all
#   .\xv6.ps1 run "cmd" ["cmd2"...]         boot, type commands, print output, quit
#   .\xv6.ps1 shell                         bash shell inside the build container
#   .\xv6.ps1 clean                         make clean
#
# demo/run work on a private copy of the repo inside the container, so they
# never touch your fs.img and can run while an interactive xv6 is open.
param(
    [Parameter(Position = 0)][string]$Action = "qemu",
    [int]$Cpus = 1,
    [ValidateSet("RR", "FCFS", "PRIO", "AGING")][string]$Sched = "RR",
    [Parameter(Position = 1, ValueFromRemainingArguments = $true)][string[]]$Cmds
)
$repo = $PSScriptRoot
$img = "xv6-env"

$demos = [ordered]@{
    fcfs     = @("schedtest", "schedtest trace 8 2 2", "schedtest both 5 5 5 30")
    bcache   = @("bcachetest")
    banker   = @("bankertest")
    priority = @("priotest")
}

function Invoke-Xv6Docker([string[]]$cmd, [switch]$Tty) {
    $flags = @("run", "--rm", "-v", "${repo}:/xv6", "-w", "/xv6")
    if ($Tty) { $flags += "-it" }
    & docker @flags $img @cmd
}

# Boot a throwaway copy of xv6, type $commands, optionally save output.
function Invoke-Xv6Isolated([string[]]$commands, [string]$outFile) {
    $quoted = ($commands | ForEach-Object { "'" + $_ + "'" }) -join " "
    $out = if ($outFile) { "--out /xv6/$outFile" } else { "" }
    $script = "cp -a /xv6 /tmp/w && cd /tmp/w && rm -f fs.img && " +
              "python3 scripts/xv6run.py --cpus $Cpus --sched $Sched --timeout 600 $out $quoted 2>&1"
    Invoke-Xv6Docker @("bash", "-c", $script)
}

switch ($Action) {
    "setup"   { docker build -t $img $repo }
    "qemu"    { Invoke-Xv6Docker @("make", "qemu", "CPUS=$Cpus", "SCHED=$Sched") -Tty }
    "shell"   { Invoke-Xv6Docker @("bash") -Tty }
    "clean"   { Invoke-Xv6Docker @("make", "clean") }
    "run"     { Invoke-Xv6Isolated $Cmds "" }
    "compare" { Invoke-Xv6Isolated $demos.fcfs "results/fcfs.txt" }   # old name
    "demo" {
        $topic = if ($Cmds) { $Cmds[0] } else { "all" }
        $topics = if ($topic -eq "all") { $demos.Keys } else { @($topic) }
        foreach ($t in $topics) {
            if (-not $demos.Contains($t)) { Write-Host "unknown topic '$t' (fcfs|bcache|banker|priority|all)"; return }
            Invoke-Xv6Isolated $demos[$t] "results/$t.txt"
            Write-Host "`nSaved to results\$t.txt`n"
        }
    }
    default   { Write-Host "unknown action '$Action' (setup|qemu|demo|run|shell|clean)" }
}
