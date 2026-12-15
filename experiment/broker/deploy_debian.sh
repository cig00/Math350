#!/usr/bin/env bash
# ==============================================================================
# EMLab Experiment Job Broker Deployment Script for Debian Google Cloud VM
# Run this on your Debian VM:
#   chmod +x deploy_debian.sh && sudo ./deploy_debian.sh
# ==============================================================================

set -e

echo "=== [1/5] Updating APT repositories & installing Python 3 dependencies ==="
sudo apt-get update
sudo apt-get install -y python3 python3-pip python3-venv sqlite3 curl ufw

echo "=== [2/5] Creating /opt/emlab_broker directory ==="
sudo mkdir -p /opt/emlab_broker
sudo mkdir -p /opt/emlab_broker/data
sudo cp emlab_broker.py /opt/emlab_broker/
sudo cp requirements.txt /opt/emlab_broker/

echo "=== [3/5] Setting up Python virtual environment ==="
cd /opt/emlab_broker
sudo python3 -m venv venv
sudo ./venv/bin/pip install --upgrade pip
sudo ./venv/bin/pip install -r requirements.txt

echo "=== [4/5] Installing systemd service ==="
cat << 'EOF' | sudo tee /etc/systemd/system/emlab-broker.service
[Unit]
Description=EMLab Experiment Job Broker (Math 350 Laboratory)
After=network.target

[Service]
Type=simple
User=root
WorkingDirectory=/opt/emlab_broker
ExecStart=/opt/emlab_broker/venv/bin/uvicorn emlab_broker:app --host 0.0.0.0 --port 8000
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

sudo systemctl daemon-reload
sudo systemctl enable emlab-broker
sudo systemctl restart emlab-broker

echo "=== [5/5] Configuring firewall for TCP port 8000 ==="
# Open firewall if ufw is active
if command -v ufw >/dev/null 2>&1; then
    sudo ufw allow 8000/tcp comment "EMLab Job Broker" || true
fi

echo "=== Deployment Complete ==="
sudo systemctl status emlab-broker --no-pager
echo ""
echo "Test broker locally with:"
echo "  curl http://localhost:8000/health"
