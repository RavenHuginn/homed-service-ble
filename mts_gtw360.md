# bluetoothd подвисает на МТС GTW360

Для решения этой проблемы использую скрипт:

cat << 'EOF' > /usr/bin/bt-watchdog.sh
#!/bin/sh
if ! dbus-send --system --dest=org.bluez --print-reply --reply-timeout=3000 / org.freedesktop.DBus.Peer.Ping >/dev/null 2>&1; then
    logger -t bt-watchdog "bluetoothd hung, restarting..."
    /etc/init.d/bluetoothd restart
fi
EOF
chmod +x /usr/bin/bt-watchdog.sh

# Добавляем проверку в cron каждые 10 минут
(crontab -l 2>/dev/null | grep -v "bt-watchdog.sh"; echo "*/10 * * * * /usr/bin/bt-watchdog.sh") | crontab -
/etc/init.d/cron restart
