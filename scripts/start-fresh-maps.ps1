# Run the optional MapRandomizer GPU service for new shuffled maps.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$revision = '8babbcc07d66033cc14f4c7c18a53e32401c5a77'
$image = "quadm-map-gen:$revision"
$config = (Resolve-Path (Join-Path $PSScriptRoot '../tools/maprando/fresh-serving.json')).Path

if (-not (Get-Command docker -ErrorAction SilentlyContinue)) {
    throw 'Install Docker Desktop with WSL 2 and NVIDIA GPU support, then run this command again.'
}
$engine = docker info --format '{{.OSType}}'
if ($LASTEXITCODE -or $engine -ne 'linux') { throw 'Start Docker with the Linux container engine and try again.' }
$installed = docker image ls --quiet $image
if ($LASTEXITCODE) { throw 'Could not read the local Docker image list.' }
if (-not $installed) {
    Write-Host 'Building the Fresh map server. The first run downloads the generator, CUDA dependencies and model.'
    docker build --tag $image "https://github.com/blkerby/map-gen.git#$revision"
    if ($LASTEXITCODE) { throw 'Could not build the Fresh map server image.' }
}

Write-Host 'Once the server reports it is running, select Fresh in QuadM. Press Ctrl+C here to stop the server.'
docker run --rm --gpus all --publish 127.0.0.1:5000:5000 --volume "${config}:/workspace/quadm-serving.json:ro" $image python python/serve.py quadm-serving.json models/model.safetensors
exit $LASTEXITCODE
